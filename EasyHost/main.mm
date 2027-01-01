#include <clap/entry.h>
#include <clap/factory/plugin-factory.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/params.h>
#include <clap/ext/latency.h>
#include <clap/ext/render.h>
#include <clap/ext/state.h>
#import <Foundation/Foundation.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Single-instance, offline CLAP host. One thread serializes CLAP main and audio
// callbacks, with no GUI, device, transport or realtime scheduling.
namespace {
using Error = std::runtime_error;
using Changes = std::vector<clap_event_param_value_t>;
constexpr uint32_t block = 2048;

struct Session {
    std::atomic<bool> pending{false};
    clap_host_t host{
        CLAP_VERSION, this, "Clearwave", "Clearwave", "https://github.com/Slakwik/Clearwave", "1.0",
        [](const clap_host_t*, const char*) -> const void* { return nullptr; },
        [](const clap_host_t*) {},
        [](const clap_host_t*) {},
        [](const clap_host_t* h) { static_cast<Session*>(h->host_data)->pending.store(true); }
    };
    void* library = nullptr;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_t* plugin = nullptr;
    const clap_plugin_params_t* params = nullptr;
    bool active = false, running = false;
    Changes changes;
    clap_input_events_t inputs{
        &changes,
        [](const clap_input_events_t* e) -> uint32_t { return static_cast<Changes*>(e->ctx)->size(); },
        [](const clap_input_events_t* e, uint32_t i) -> const clap_event_header_t* {
            auto& list = *static_cast<Changes*>(e->ctx);
            return i < list.size() ? &list[i].header : nullptr;
        }
    };
    clap_output_events_t outputs{nullptr, [](const clap_output_events_t*,const clap_event_header_t*) {return true;}};

    ~Session() {
        if (running) plugin->stop_processing(plugin);
        if (active) plugin->deactivate(plugin);
        if (plugin) plugin->destroy(plugin);
        if (entry) entry->deinit();
        if (library) dlclose(library);
    }
    void open(const char* path) {
        NSURL* bundle = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path] isDirectory:YES].standardizedURL;
        NSURL* executable = [NSBundle bundleWithURL:bundle].executableURL;
        if (!executable) throw Error("В плагине EasyAudio нет исполняемого файла. Переустановите Clearwave.");
        library = dlopen(executable.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
        if (!library) {
            // The UI shows only the final line. Keep the loader's diagnostic in the log.
            if (const char* detail=dlerror()) std::fprintf(stderr,"%s\n",detail);
            throw Error("Не удалось загрузить плагин EasyAudio. Переустановите Clearwave.");
        }
        auto api = static_cast<const clap_plugin_entry_t*>(dlsym(library, "clap_entry"));
        if (!api || !clap_version_is_compatible(api->clap_version) || !api->init(bundle.fileSystemRepresentation))
            throw Error("Не удалось загрузить модуль CLAP. Проверьте версию плагина.");
        entry = api;
        auto factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
        if (!factory || factory->get_plugin_count(factory)!=1) throw Error("В модуле CLAP должен быть ровно один эффект.");
        auto desc = factory->get_plugin_descriptor(factory, 0);
        if (!desc || !clap_version_is_compatible(desc->clap_version)) throw Error("Описание плагина повреждено или несовместимо с этой версией CLAP.");
        plugin = factory->create_plugin(factory, &host, desc->id);
        if (!plugin || !plugin->init(plugin)) throw Error("Не удалось подготовить эффект CLAP к работе.");
        params = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin,CLAP_EXT_PARAMS));
        if (!params) throw Error("Плагин не предоставил доступ к параметрам.");
    }
    static constexpr size_t stateLimit = 16 * 1024 * 1024;
    const clap_plugin_state_t* stateAPI() const {
        auto api = static_cast<const clap_plugin_state_t*>(plugin->get_extension(plugin,CLAP_EXT_STATE));
        if (!api) throw Error("Плагин не поддерживает сохранение и загрузку настроек.");
        return api;
    }
    void loadState(const char* path) {
        std::unique_ptr<FILE,decltype(&fclose)> file(fopen(path,"rb"),fclose);
        if (!file || fseeko(file.get(),0,SEEK_END)) throw Error("Не удалось открыть файл настроек EasyAudio.");
        const auto bytes=ftello(file.get());
        if (bytes<=0 || bytes>static_cast<off_t>(stateLimit)) throw Error("Файл настроек EasyAudio пуст или превышает 16 МиБ.");
        // JUCE's CLAP wrapper accepts invalid bytes and silently falls back to
        // defaults. Check EasyAudio's binary XML envelope before handing it off.
        std::rewind(file.get());
        uint32_t header[2];
        if (std::fread(header,sizeof(header),1,file.get())!=1 || header[0]!=0x21324356 ||
            static_cast<off_t>(header[1])+9!=bytes || bytes<17 || fseeko(file.get(),-9,SEEK_END))
            throw Error("Заголовок файла настроек EasyAudio повреждён.");
        char tail[9];
        if (std::fread(tail,1,sizeof(tail),file.get())!=sizeof(tail) || std::memcmp(tail,"</STATE>",sizeof(tail)))
            throw Error("Файл настроек EasyAudio записан не полностью.");
        std::rewind(file.get());
        clap_istream_t in{file.get(), [](const clap_istream_t* stream,void* dest,uint64_t count)->int64_t {
            auto f=static_cast<FILE*>(stream->ctx);
            auto n=std::fread(dest,1,std::min<uint64_t>(count,stateLimit),f);
            return std::ferror(f) ? -1 : static_cast<int64_t>(n);
        }};
        if (!stateAPI()->load(plugin,&in) || ftello(file.get())!=bytes || std::ferror(file.get()))
            throw Error("Не удалось загрузить настройки EasyAudio.");
    }
    void saveState(const char* path) {
        using Bytes=std::vector<uint8_t>;
        Bytes bytes;
        clap_ostream_t out{&bytes, [](const clap_ostream_t* stream,const void* source,uint64_t count)->int64_t {
            auto& data=*static_cast<Bytes*>(stream->ctx);
            if (!count) return 0;
            if (count>stateLimit-data.size()) return -1;
            auto p=static_cast<const uint8_t*>(source);
            try { data.insert(data.end(),p,p+count); } catch (...) { return -1; }
            return static_cast<int64_t>(count);
        }};
        if (!stateAPI()->save(plugin,&out) || bytes.empty()) throw Error("Не удалось подготовить настройки EasyAudio к сохранению.");
        NSData* state=[NSData dataWithBytes:bytes.data() length:bytes.size()];
        if (![state writeToFile:[NSString stringWithUTF8String:path] atomically:YES])
            throw Error("Не удалось записать настройки EasyAudio в файл.");
    }
    void configure(bool list, int argc, char** argv) {
        std::vector<clap_param_info_t> all(params->count(plugin));
        for (uint32_t i=0;i<all.size();++i) {
            auto& p = all[i];
            if (!params->get_info(plugin,i,&p)) throw Error("Не удалось прочитать параметр EasyAudio.");
            if (list) std::printf("%s\t%u\t%.10g\t%.10g\t%.10g\n",p.name,p.id,p.min_value,p.max_value,p.default_value);
        }
        if (list) return;
        for (int i=6;i<argc;++i) {
            std::string arg(argv[i]);
            auto pos = arg.rfind('=');
            if (pos == std::string::npos) throw Error("Expected parameter=value");
            auto name = arg.substr(0,pos);
            auto it = std::find_if(all.begin(),all.end(),[&](const auto& p){return name==p.name;});
            if (it==all.end() || (it->flags & CLAP_PARAM_IS_READONLY)) throw Error("Параметр «"+name+"» неизвестен или доступен только для чтения.");
            const char* text = argv[i] + pos + 1;
            char* end = nullptr;
            double normal = std::strtod(text,&end);
            if (!*text || *end || !(normal>=0 && normal<=1)) throw Error("Для параметра «"+name+"» нужно значение от 0 до 1.");
            double value = it->min_value + (it->max_value-it->min_value)*normal;
            if (it->flags&CLAP_PARAM_IS_STEPPED) value = std::round(value);
            changes.push_back({{sizeof(clap_event_param_value_t),0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_PARAM_VALUE,0},
                               it->id,it->cookie,-1,-1,-1,-1,value});
        }
        params->flush(plugin,&inputs,&outputs);
        changes.clear();
    }
    uint32_t begin(double rate) {
        auto ports = static_cast<const clap_plugin_audio_ports_t*>(plugin->get_extension(plugin,CLAP_EXT_AUDIO_PORTS));
        auto latency = static_cast<const clap_plugin_latency_t*>(plugin->get_extension(plugin,CLAP_EXT_LATENCY));
        if (!latency || !ports) throw Error("Плагин не сообщил данные о задержке или аудиопортах.");
        for (bool input: {true,false}) {
            clap_audio_port_info_t info{};
            if (ports->count(plugin,input)!=1 || !ports->get(plugin,0,input,&info) || info.channel_count!=2)
                throw Error("Для обработки нужны стереовход и стереовыход плагина.");
        }
        auto render = static_cast<const clap_plugin_render_t*>(plugin->get_extension(plugin,CLAP_EXT_RENDER));
        if (render && !render->set(plugin,CLAP_RENDER_OFFLINE)) throw Error("Плагин не поддерживает обработку без воспроизведения.");
        active = plugin->activate(plugin,rate,1,block);
        if (!active) throw Error("Не удалось включить эффект CLAP.");
        auto delay = latency->get(plugin);
        if (delay>rate*5) throw Error("Задержка плагина превышает 5 с.");
        running = plugin->start_processing(plugin);
        if (!running) throw Error("Не удалось начать обработку в плагине.");
        return delay;
    }
    void render(const char* from, const char* to, double rate, int channels) {
        if (!(rate>=22050 && rate<=192000) || (channels!=1 && channels!=2)) throw Error("Нужна моно- или стереозапись с частотой дискретизации от 22 050 до 192 000 Гц.");
        using File = std::unique_ptr<FILE,decltype(&fclose)>;
        File src(fopen(from,"rb"),fclose);
        if (!src || fseeko(src.get(),0,SEEK_END)) throw Error("Не удалось открыть исходную запись.");
        auto bytes = ftello(src.get());
        if (bytes<=0 || bytes%(channels*sizeof(float))) throw Error("Исходная запись пуста или повреждена.");
        const int64_t frames = bytes/(channels*sizeof(float));
        std::rewind(src.get());
        const int64_t delay = begin(rate);
        File dest(fopen(to,"wbx"),fclose);
        if (!dest) throw Error("Не удалось создать файл для обработанной записи.");
        float a[2][block], b[2][block], raw[2*block];
        float *ap[]={a[0],a[1]}, *bp[]={b[0],b[1]};
        clap_audio_buffer_t input{ap,nullptr,2,0,0}, output{bp,nullptr,2,0,0};
        clap_process_t process{};
        process.audio_inputs=&input;
        process.audio_outputs=&output;
        process.audio_inputs_count=process.audio_outputs_count=1;
        process.in_events=&inputs;process.out_events=&outputs;
        int progress = -1;
        // Flush the delay with silence, discarding the corresponding initial frames.
        const int64_t total = frames+delay;
        for (int64_t start=0;start<total;start+=block) {
            auto n = std::min<int64_t>(block,total-start);
            auto count = std::clamp<int64_t>(frames-start,0,n)*channels;
            if (std::fread(raw,sizeof(float),count,src.get())!=static_cast<size_t>(count)) throw Error("Не удалось прочитать исходную запись целиком.");
            std::fill(raw+count,raw+n*channels,0.f);
            for (int i=0;i<n;++i) {
                a[0][i]=raw[i*channels]; a[1][i]=raw[(i+1)*channels-1];
                b[0][i]=b[1][i]=0;
            }
            if (pending.exchange(false)) plugin->on_main_thread(plugin);
            process.frames_count=n; process.steady_time=start;
            output.constant_mask=0;
            if (plugin->process(plugin,&process)==CLAP_PROCESS_ERROR) throw Error("Плагин прервал обработку трека.");
            size_t samples=0;
            for (int i=std::max<int64_t>(0,delay-start);i<n;++i) {
                const float l=b[0][i], r=b[1][i];
                if (!std::isfinite(l)||!std::isfinite(r)) throw Error("Плагин вернул некорректное значение аудиосигнала.");
                if (channels==1) raw[samples++]=0.5f*l+0.5f*r;
                else {raw[samples++]=l;raw[samples++]=r;}
            }
            if (std::fwrite(raw,sizeof(float),samples,dest.get())!=samples) throw Error("Не удалось записать обработанный трек целиком.");
            int percent=static_cast<int>(100.0*(start+n)/total);
            if (percent!=progress) {
                progress=percent;
                std::printf("%.2f\n",percent/100.0);
                std::fflush(stdout);
            }
        }
        if (std::fclose(dest.release())) throw Error("Не удалось завершить запись файла.");
    }
};
}
#ifndef EASYHOST_NO_MAIN
int main(int argc,char** argv) {
    @autoreleasepool {
        try {
            const bool list=argc==3 && !std::strcmp(argv[2],"--list");
            if (!list && argc<6) throw Error("Expected plugin input output rate channels [name=value ...]");
            Session session;
            session.open(argv[1]);
            if (argc>6 && !std::strcmp(argv[6],"--state")) {
                if (argc!=8) throw Error("Expected --state FILE");
                session.loadState(argv[7]);
            } else session.configure(list,argc,argv);
            if (!list) session.render(argv[2],argv[3],std::stod(argv[4]),std::stoi(argv[5]));
            return 0;
        } catch (const std::exception& e) {
            std::fprintf(stderr,"%s\n",e.what());
            return 1;
        }
    }
}
#endif
