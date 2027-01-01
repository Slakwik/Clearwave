#pragma once
#import <AVFoundation/AVFoundation.h>

// Called on the GUI thread. The engine plays already rendered buffers, never
// calling the plug-in or touching a file from its real-time render callback.
namespace {
class Transport {
    struct Queue {
        std::atomic<int> count{0};
        std::atomic<int64_t> rendered{0};
    };
    Session& s;
    AVAudioFile* file = nil;
    AVAudioFormat* stereo = nil;
    AVAudioPCMBuffer* input = nil;
    AVAudioEngine* engine = nil;
    AVAudioPlayerNode* node = nil;
    std::shared_ptr<Queue> queue;
    int64_t cursor=0, length=0, scheduled=0, clock=0;
    uint32_t latency=0;
    double rate=0, drainUntil=0;
    bool mono=false;

    void activate() {
        auto p=s.plugin;
        auto ports=static_cast<const clap_plugin_audio_ports_t*>(p->get_extension(p,CLAP_EXT_AUDIO_PORTS));
        auto delay=static_cast<const clap_plugin_latency_t*>(p->get_extension(p,CLAP_EXT_LATENCY));
        auto mode=static_cast<const clap_plugin_render_t*>(p->get_extension(p,CLAP_EXT_RENDER));
        if (!ports || !delay) throw Error("Плагин не сообщил данные о задержке или аудиопортах.");
        for (bool in : {true,false}) {
            clap_audio_port_info_t info{};
            if (ports->count(p,in)!=1 || !ports->get(p,0,in,&info) || info.channel_count!=2)
                throw Error("Для прослушивания нужны стереовход и стереовыход плагина.");
        }
        if (mode && !mode->set(p,CLAP_RENDER_REALTIME)) throw Error("Плагин не поддерживает обработку в реальном времени.");
        s.active=p->activate(p,rate,1,block);
        if (!s.active) throw Error("Не удалось подготовить плагин к прослушиванию.");
        latency=delay->get(p);
        if (latency>5*rate) throw Error("Задержка при прослушивании превышает 5 с.");
    }

    int64_t position() const {
        if (!queue) return cursor;
        AVAudioTime* when=node.lastRenderTime;
        AVAudioTime* now=when ? [node playerTimeForNodeTime:when] : nil;
        auto n=now.sampleTimeValid ? static_cast<int64_t>(now.sampleTime) : queue->rendered.load();
        return std::clamp(cursor+n,cursor,scheduled);
    }

    // Always advance the plug-in by exactly n frames, including a silent
    // tail at EOF. Prime it by its reported delay before queuing any audio.
    AVAudioPCMBuffer* process(uint32_t n) {
        float a[2][block]={};
        uint32_t consumed=0;
        while (consumed<n && file.framePosition<length) {
            uint32_t want=static_cast<uint32_t>(std::min<int64_t>(n-consumed,length-file.framePosition));
            NSError* e=nil;
            if (![file readIntoBuffer:input frameCount:want error:&e] || !input.frameLength)
                throw Error("Не удалось прочитать фрагмент трека для прослушивания.");
            for (int c=0;c<2;++c)
                std::copy_n(input.floatChannelData[mono ? 0:c],input.frameLength,a[c]+consumed);
            consumed+=input.frameLength;
        }
        AVAudioPCMBuffer* output=[[AVAudioPCMBuffer alloc] initWithPCMFormat:stereo frameCapacity:n];
        if (!output) throw Error("Не удалось выделить память для буфера воспроизведения.");
        output.frameLength=n;
        float* ap[]={a[0],a[1]};
        float* bp[]={output.floatChannelData[0],output.floatChannelData[1]};
        clap_audio_buffer_t in{ap,nullptr,2,0,0},out{bp,nullptr,2,0,0};
        clap_process_t proc{};
        proc.steady_time=clock;
        proc.frames_count=n;
        proc.audio_inputs=&in;
        proc.audio_outputs=&out;
        proc.audio_inputs_count=proc.audio_outputs_count=1;
        proc.in_events=&s.inputs;
        proc.out_events=&s.outputs;
        if (s.plugin->process(s.plugin,&proc)==CLAP_PROCESS_ERROR) throw Error("Не удалось обработать трек при прослушивании.");
        clock+=n;
        for (uint32_t i=0;i<n;++i) {
            if (!std::isfinite(bp[0][i]) || !std::isfinite(bp[1][i])) throw Error("При прослушивании плагин вернул некорректное значение аудиосигнала.");
            if (mono) bp[0][i]=bp[1][i]=(bp[0][i]+bp[1][i])*0.5f;
        }
        return output;
    }

    void fill() {
        const int fade=static_cast<int>(rate*0.004);
        while (scheduled<length && queue->count.load()<4) {
            const uint32_t n=static_cast<uint32_t>(std::min<int64_t>(length-scheduled,block));
            AVAudioPCMBuffer* audio=process(n);
            for (uint32_t i=0;i<n;++i) {
                int64_t distance=std::min(scheduled+i-cursor,length-scheduled-i-1);
                if (distance<fade) {
                    const float gain=float(distance)/fade;
                    for (int c=0;c<2;++c) audio.floatChannelData[c][i]*=gain;
                }
            }
            scheduled+=n;
            // Each seek gets a fresh queue. A late completion may outlive
            // this Transport, and can only touch the old counters.
            auto q=queue;
            ++q->count;
            auto stage=scheduled==length ? AVAudioPlayerNodeCompletionDataPlayedBack
                                         : AVAudioPlayerNodeCompletionDataRendered;
            [node scheduleBuffer:audio completionCallbackType:stage completionHandler:^(AVAudioPlayerNodeCompletionCallbackType) {
                q->rendered.fetch_add(n);
                --q->count;
            }];
        }
    }

public:
    Transport(Session& session,const char* path):s(session) {
        NSError* error=nil;
        NSURL* url=[NSURL fileURLWithPath:[NSString stringWithUTF8String:path]];
        file=[[AVAudioFile alloc] initForReading:url commonFormat:AVAudioPCMFormatFloat32
                                  interleaved:NO error:&error];
        if (!file || file.length<=0) throw Error("Не удалось открыть трек для прослушивания.");
        AVAudioFormat* format=file.processingFormat;
        length=file.length;
        mono=format.channelCount==1;
        rate=format.sampleRate;
        if ((!mono && format.channelCount!=2) || !(rate>=22050 && rate<=192000))
            throw Error("Для прослушивания нужна моно- или стереозапись с частотой дискретизации от 22 050 до 192 000 Гц.");
        stereo=[[AVAudioFormat alloc] initStandardFormatWithSampleRate:rate channels:2];
        input=[[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:block];
        if (!input || !stereo) throw Error("Не удалось подготовить аудиоданные для прослушивания.");
        activate();
    }
    Transport(const Transport&)=delete;
    ~Transport() {
        pause();
        [engine stop];
        if (s.active) {s.plugin->deactivate(s.plugin);s.active=false;}
    }
    bool playing() const {return bool(queue);}
    double time() const {return double(position())/rate;}
    double duration() const {return double(length)/rate;}

    void play() {
        if (playing()) return;
        if (cursor>=length) cursor=0;
        if (!s.active) activate();
        if (!engine) {
            engine=[AVAudioEngine new];
            node=[AVAudioPlayerNode new];
            [engine attachNode:node];
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
            if (@available(macOS 27, *)) {
                NSError* error=nil;
                if (![engine connect:node to:engine.mainMixerNode format:stereo error:&error]) {
                    engine=nil;node=nil;
                    throw Error("Не удалось подключить проигрыватель к микшеру.");
                }
            } else
#endif
            { [engine connect:node to:engine.mainMixerNode format:stereo]; }
        }
        scheduled=cursor;drainUntil=0;
        queue=std::make_shared<Queue>();
        try {
            s.plugin->reset(s.plugin);
            s.running=s.plugin->start_processing(s.plugin);
            if (!s.running) throw Error("Не удалось начать обработку в реальном времени.");
            const int64_t warm=std::min<int64_t>(cursor,static_cast<int64_t>(rate*0.1));
            file.framePosition=cursor-warm;
            int64_t skip=warm+latency;
            while (skip>0) {
                const uint32_t n=static_cast<uint32_t>(std::min<int64_t>(skip,block));
                process(n);skip-=n;
            }
            fill();
            NSError* error=nil;
            if (![engine startAndReturnError:&error]) throw Error("Не удалось запустить устройство вывода звука.");
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
            if (@available(macOS 27, *)) {
                if (![node playAndReturnError:&error]) throw Error("Не удалось запустить воспроизведение.");
            } else
#endif
            { [node play]; }
        } catch (...) {pause();throw;}
    }

    void pause() {
        if (!playing()) return;
        cursor=position();
        queue.reset();
        [node stop];
        [engine pause];
        if (s.running) {s.plugin->stop_processing(s.plugin);s.running=false;}
    }
    void seek(double seconds) {
        if (!std::isfinite(seconds)) return;
        bool resume=playing();
        pause();
        cursor=std::clamp<int64_t>(std::llround(std::clamp(seconds,0.,duration())*rate),0,length);
        if (resume && cursor<length) play();
    }
    void restart() {
        bool resume=playing();
        pause();
        if (s.active) {s.plugin->deactivate(s.plugin);s.active=false;}
        activate();
        if (resume) play();
    }
    void pump() {
        if (!playing()) return;
        if (scheduled==length) {
            // Some output devices do not report the final played-back
            // callback. Keep the node alive long enough to drain their queue.
            if (drainUntil==0 && position()==length)
                drainUntil=NSProcessInfo.processInfo.systemUptime+node.outputPresentationLatency+0.12;
            if (queue->count.load()==0 || (drainUntil>0 && NSProcessInfo.processInfo.systemUptime>=drainUntil)) {
                pause();cursor=length;return;
            }
        }
        if (!engine.running || !node.playing) {pause();return;}
        try {fill();} catch (...) {pause();throw;}
    }
};
}
