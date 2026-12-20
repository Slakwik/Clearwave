import SwiftUI
import AVFoundation
import UniformTypeIdentifiers

let mint = Color(red:0.38,green:0.92,blue:0.81)
let dir = FileManager.default.temporaryDirectory.appendingPathComponent("Clearwave-"+UUID().uuidString)
let supportedFormats = ["mp3","mp4","m4a","wav","aiff","aif","flac"]
let types = supportedFormats.compactMap { UTType(filenameExtension:$0) }
func stamp(_ t:Double)->String { String(format:"%d:%02d",Int(t)/60,Int(t)%60) }

@MainActor final class Studio:ObservableObject {
    @Published var mode=4
    @Published var section=1
    @Published var master=MasterSettings()
    @Published var listenDelta=false
    @Published var cycle:Double?
    @Published var blind:Bool?
    let splitAvailable=canAutoSplit()
    var removed:AVAudioPlayer?
    func audition(_ selection:Int) {
        player?.pause()
        let pos=player?.currentTime ?? time
        let wasDelta=listenDelta
        listenDelta=selection==2 && removed != nil
        if listenDelta,let info=result?.master {
            status=String(format:"Разница очистки • %+.1f дБ только в мониторе",info.deltaGain)
        } else if wasDelta {masterChanged()}
        before=selection==0
        player?.currentTime=pos
        if playing {player?.play()}
    }
    func blindTest() {
        if let flip=blind {
            status=flip ? "A — мастер, B — оригинал" : "A — оригинал, B — мастер"
            blind=nil
        } else {
            let flip=Bool.random()
            blind=flip;match=true;balance()
            audition(flip ? 1:0)
            status="Сравните A и B. Нажмите «Показать», чтобы узнать ответ."
        }
    }
    func masterChanged() {
        guard mode==4,!busy,let result else {return}
        dirty=result.master?.settings != master
        status=dirty ? "Соберите мастер для новых настроек" : "Мастер готов"
    }
    @Published var eco=true
    @Published var restoration=0.65
    @Published var rendering:Task<ResultFile,Error>?
    @Published var apolloSeconds:Double?
    @Published var strength=0.55
    var advanced:Bool {mode==1}
    var configuration:Controls {
        if mode==3 {return Controls(eco:eco,apollo:restoration)}
        if mode==2 {return Controls(neural:strength)}
        return advanced ? Controls(advanced:knobs) : controls
    }
    func jump() {
        guard let marks=result?.marks,let i=marks.indices.max(by:{marks[$0]<marks[$1]}),marks[i]>0 else {return}
        time=max(0,duration*Double(i)/200-1)
        player?.currentTime=time
    }
    @Published var knobs=Advanced()
    @Published var match=true
    var applied=Controls()
    func balance() {
        live?.update(knobs,before,match)
        let ratio=max(0.001,result?.previewRatio ?? 1)
        original?.volume=match ? Float(min(1,ratio)) : 1
        clean?.volume=match ? Float(min(1,1/ratio)) : 1
    }
    func changed() {
        guard result != nil,!busy else {return}
        if mode==4 {masterChanged();return}
        if advanced,let live {
            before=false
            live.update(knobs,false,match)
            dirty=false;status="Эквалайзер работает в реальном времени"
            return
        }
        dirty = configuration != applied
        status = dirty ? "Примените настройки для прослушивания" : "Готово к прослушиванию"
        if mode==3 && apolloSeconds==nil {dirty=true;status="Настройте обработку и запустите Apollo"}
    }
    func switchMode(_ value:Int) {
        guard value != mode else {return}
        let resume=playing
        if let current=live {
            current.pause();time=current.time;playing=false;live=nil
            player?.currentTime=time
        }
        if listenDelta {audition(1)}
        cycle=nil;blind=nil
        mode=value
        if result==nil && src != nil {
            dirty=true;status="Настройте обработку и повторите расчёт"
        }
        if let result {
            if mode==4 {
                player?.pause();playing=false;select(true)
                if result.master?.settings==master {dirty=false;status="Мастер готов"}
                else {dirty=true;status="Выберите настройки и соберите мастер"}
                return
            }
            if advanced,let raw {
                if let p=player {p.pause();time=p.currentTime}
                playing=false;busy=true;status="Подготовка эквалайзера…"
                knobs=result.suggested
                Task {
                    do {try await startLive(raw,resume:resume)}
                    catch {dirty=true;status=error.localizedDescription}
                    busy=false
                }
                return
            }
            if mode==3 && apolloSeconds==nil {
                player?.pause(); playing=false; select(true)
                dirty=true; status="Выберите параметры и нажмите «Запустить Apollo»"
            } else {process()}
        }
    }
    @Published var controls = Controls()
    @Published var src:URL?
    @Published var result:ResultFile?
    @Published var status = "Перетащите трек в окно"
    @Published var hover=false
    @Published var busy = false
    @Published var amount = 0.0
    @Published var before = false
    @Published var playing = false
    @Published var time = 0.0
    @Published var dirty = false
    @Published var cover:NSImage?
    var live:LivePlayer?
    func seek(_ t:Double) {
        time=t
        if cycle != nil {cycle=min(t,max(0,duration-8))}
        if let live {live.time=t} else {player?.currentTime=t}
    }
    func tick() {
        guard playing else {return}
        if let start=cycle,let p=player,mode==4,p.currentTime>=start+8 || !p.isPlaying {
            p.currentTime=start
            if !p.isPlaying {p.play()}
            time=start
            return
        }
        if let live {
            if live.finished || !live.engine.isRunning {
                live.pause();playing=false;time=live.finished ? duration : live.time
            } else {time=live.time}
        } else if let player {playing=player.isPlaying;time=playing ? player.currentTime : duration}
    }
    func startLive(_ input:URL, resume:Bool) async throws {
        let pcm=try await Task.detached(priority:.userInitiated){try LivePlayer.read(input)}.value
        let live=LivePlayer(pcm,knobs)
        self.live=live;live.time=time;before=false
        live.update(knobs,false,match)
        dirty=false;status="Эквалайзер работает в реальном времени"
        if resume {do {try live.play();playing=true} catch {status=error.localizedDescription}}
    }
    var raw:URL?
    var original,clean:AVAudioPlayer?
    var player:AVAudioPlayer? {listenDelta ? removed : (before ? original : clean)}
    var duration:Double {player?.duration ?? 0}
    func choose() {
        let p = NSOpenPanel()
        p.allowedContentTypes = types
        if p.runModal() == .OK, let url = p.url {load(url)}
    }
    func load(_ url:URL) {
        guard !busy else {return}
        guard supportedFormats.contains(url.pathExtension.lowercased()) else {status="Поддерживаются MP3, M4A, MP4, WAV, FLAC и AIFF";return}
        live?.pause();live=nil;player?.stop(); playing=false; time=0
        apolloSeconds=nil;cycle=nil;blind=nil;listenDelta=false;removed=nil
        if let src,src != url,master.voice != nil || master.music != nil {
            master.voice=nil;master.music=nil;master.stems=false
        }
        for file in [raw,raw?.appendingPathExtension("restored.wav"),raw?.appendingPathExtension("instrumental.wav"),result?.master?.delta,result?.url].compactMap({$0}) {try? FileManager.default.removeItem(at:file)}
        original=nil; clean=nil; result=nil; raw=nil; src=url; cover=nil
        process()
    }
    func process() {
        guard let source=src,!busy else {return}
        busy=true; amount=0
        let started=Date()
        let cached=raw.map {FileManager.default.fileExists(atPath:$0.appendingPathExtension("restored.wav").path)} ?? false
        status=mode==4 ? "Подготовка мастера…" : mode==3 ? (cached ? "Смешивание…" : "Apollo • Реставрация…") : "Обработка…"
        time=player?.currentTime ?? 0; player?.pause(); playing=false
        blind=nil
        let chain=mode==4 ? master:nil
        let config=configuration, input=raw ?? dir.appendingPathComponent(UUID().uuidString+".wav"), needsDecode=raw==nil
        Task {
            do {
                let job = Task.detached(priority:.utility) {
                    try FileManager.default.createDirectory(at:dir,withIntermediateDirectories:true)
                    if needsDecode {try decode(source,input)}
                    try Task.checkCancellation()
                    if let chain {
                        var last="",percent = -1
                        return try makeMaster(input,dir,chain) { label,fraction in
                            let next=Int(fraction*100)
                            if last != label || next != percent {
                                last=label;percent=next
                                DispatchQueue.main.async {self.status=label;self.amount=fraction}
                            }
                        }
                    }
                    let actual=config.advanced==nil ? config : Controls()
                    var step=0
                    return try render(input,dir,actual) { value in
                        if Int(value*100)>step {
                            step=Int(value*100)
                            DispatchQueue.main.async {self.amount=value}
                        }
                    }
                }
                rendering=job
                let ready=try await job.value
                rendering=nil
                if mode==3 && (!cached || apolloSeconds==nil) {apolloSeconds=Date().timeIntervalSince(started)}
                let a = try AVAudioPlayer(contentsOf:input), b = try AVAudioPlayer(contentsOf:ready.url)
                let difference=try ready.master?.delta.map {try AVAudioPlayer(contentsOf:$0)}
                listenDelta=false;removed=difference
                for old in [result?.url,result?.master?.delta].compactMap({$0}) {try? FileManager.default.removeItem(at:old)}
                raw=input; original=a; clean=b; result=ready; before=false
                if advanced && needsDecode {knobs=ready.suggested}
                applied=configuration
                balance()
                b.currentTime=time; dirty=false; status="Готово к прослушиванию"
                if mode==4 {
                    status=String(format:"Мастер готов  •  %.1f с",Date().timeIntervalSince(started))
                }
                if advanced {try await startLive(input,resume:false)}
                if needsDecode {
                    let metadata = try? await AVURLAsset(url:source).load(.commonMetadata)
                    if let item=metadata?.first(where:{$0.commonKey == .commonKeyArtwork}), let bytes=try? await item.load(.dataValue) {cover=NSImage(data:bytes)}
                }
            } catch {
                rendering=nil
                if needsDecode && raw==nil {
                    try? FileManager.default.removeItem(at:input)
                    try? FileManager.default.removeItem(at:input.appendingPathExtension("restored.wav"))
                    try? FileManager.default.removeItem(at:input.appendingPathExtension("instrumental.wav"))
                }
                status=error is CancellationError ? "Обработка остановлена" : error.localizedDescription
                dirty=true
            }
            busy=false
        }
    }
    func toggle() {
        guard let p=player,!busy else {return}
        if let live {
            if playing {live.pause();time=live.time;playing=false}
            else {do {try live.play();playing=true} catch {status=error.localizedDescription}}
            return
        }
        if p.isPlaying {p.pause()} else {if time>=duration {p.currentTime=0}; p.play()}
        playing=p.isPlaying
    }
    func select(_ value:Bool) {
        guard before != value else {return}
        if let live {before=value;live.update(knobs,value,match);return}
        let pos=player?.currentTime ?? 0
        player?.pause(); before=value; player?.currentTime=pos
        if playing {player?.play()}
    }
    func save() {
        guard let source=src,let wav=result?.url,!dirty,!busy else {return}
        let p=NSSavePanel()
        p.allowedContentTypes=[.mp3]
        let suffix=mode==4 ? " - Master.mp3" : mode==3 ? " - Apollo \(Int((restoration*100).rounded())).mp3" : " - Clearwave.mp3"
        p.nameFieldStringValue=source.deletingPathExtension().lastPathComponent+suffix
        guard p.runModal() == .OK, let dest=p.url else {return}
        let protectedFiles=[source,master.voice,master.music,master.reference].compactMap{$0?.resolvingSymlinksInPath().standardizedFileURL}
        if protectedFiles.contains(dest.resolvingSymlinksInPath().standardizedFileURL) {status="Выберите другое имя, чтобы сохранить исходные файлы";return}
        let ceiling=mode==4 ? result?.master?.settings.ceiling : nil
        let input=raw, settings=configuration
        busy=true; amount=0; status="Экспорт MP3…"
        Task {
            do {
                let stats=try await Task.detached(priority:.utility) {
                    let tmp=dir.appendingPathComponent(UUID().uuidString+".mp3")
                    defer {try? FileManager.default.removeItem(at:tmp)}
                    var rendered:URL?
                    defer {if let rendered {try? FileManager.default.removeItem(at:rendered)}}
                    if settings.advanced != nil,let input {
                        rendered=try render(input,dir,settings) { value in
                            DispatchQueue.main.async {self.amount=value*0.85}
                        }.url
                    }
                    var stats=""
                    if let ceiling {
                        stats=try exportMaster(wav,source,tmp,ceiling){ amount in
                            DispatchQueue.main.async {self.amount=amount}
                        }
                    } else {try encode(rendered ?? wav,source,tmp)}
                    try Data(contentsOf:tmp,options:.mappedIfSafe).write(to:dest,options:.atomic)
                    return stats
                }.value
                status="Сохранено • "+(stats.isEmpty ? dest.lastPathComponent : stats)
                NSWorkspace.shared.activateFileViewerSelecting([dest])
            } catch {status=error.localizedDescription}
            busy=false
        }
    }
}
final class DialDrag:ObservableObject {var initial:Double?}
struct Dial:View {
    let label,frequency:String
    @Binding var value:Double
    let suggested:Double
    @StateObject private var drag=DialDrag()
    var body:some View {
        VStack(spacing:4) {
            Text(label).font(.headline)
            Text(frequency).foregroundStyle(.secondary).font(.caption)
            ZStack {
                Circle().trim(from:0,to:0.75).stroke(.white.opacity(0.14),style:StrokeStyle(lineWidth:5,lineCap:.round)).rotationEffect(.degrees(135))
                Circle().trim(from:0,to:value*0.75).stroke(mint,style:StrokeStyle(lineWidth:5,lineCap:.round)).rotationEffect(.degrees(135))
                Circle().fill(Color(white:0.19)).padding(6).shadow(radius:3,y:2)
                Capsule().fill(.white).frame(width:3,height:11).offset(y:-16).rotationEffect(.degrees(-135+270*value))
            }.frame(width:60,height:60).padding(.top,5).contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance:2).onChanged { g in
                if drag.initial==nil {drag.initial=value}
                value=min(1,max(0,(drag.initial ?? value)-g.translation.height/125))
            }.onEnded {_ in drag.initial=nil})
            .onTapGesture(count:2){value=suggested}
            .accessibilityLabel(label).accessibilityAdjustableAction {d in value=min(1,max(0,value+(d == .increment ? 0.05 : -0.05)))}
            Text(String(format:"%.1f дБ",6*value)).monospacedDigit().foregroundStyle(mint)
        }.frame(maxWidth:.infinity)
    }
}
struct CompareControls:View {
    @ObservedObject var m:Studio
    var body:some View {
        if m.result?.master != nil {
            Button {
                if m.cycle != nil {m.cycle=nil}
                else {
                    let start=min(m.time,max(0,m.duration-8))
                    m.cycle=start
                    if start<m.time {m.seek(start)}
                }
            } label:{
                Image(systemName:"repeat")
                Text("8 с")
            }.foregroundStyle(m.cycle==nil ? Color.white:mint).help("Повторять 8 секунд от текущего места")
            Toggle("LUFS",isOn:$m.match).toggleStyle(.checkbox).disabled(m.blind != nil || m.listenDelta)
                .help("Выровнять интегральную громкость оригинала и мастера при сравнении")
            Button(m.blind==nil ? "Вслепую" : "Показать"){m.blindTest()}
            if let flip=m.blind {
                Picker("",selection:Binding(get:{m.before != flip},set:{m.audition($0 != flip ? 0:1)})) {
                    Text("A").tag(true);Text("B").tag(false)
                }.labelsHidden().pickerStyle(.segmented).frame(width:136)
            } else {
                Picker("",selection:Binding(get:{m.listenDelta ? 2 : m.before ? 0:1},set:{m.audition($0)})) {
                    Text("Оригинал").tag(0);Text(m.dirty ? "Прошлый" : "Мастер").tag(1)
                    if m.removed != nil {Text("Что убрано").tag(2)}
                }.labelsHidden().pickerStyle(.segmented).frame(width:281)
                .help("«Что убрано» воспроизводит только разницу до и после спектральной очистки")
            }
        } else {Text("Оригинал").foregroundStyle(.secondary)}
    }
}
struct Panel:View {
    @StateObject var m=Studio()
    func control(_ title:String,_ hint:String,_ v:Binding<Double>)->some View {
        VStack(spacing:5) {
            HStack {Text(title).font(.headline); Spacer();Text("\(Int((v.wrappedValue*100).rounded()))%").monospacedDigit().foregroundStyle(mint)}
            Slider(value:v,in:0...1)
            Text(hint).font(.caption).foregroundStyle(.secondary).frame(maxWidth:.infinity,alignment:.leading)
        }.padding(16).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
    }
    var waveform:some View {
        Canvas { ctx,size in
            let values=m.result?.bars ?? []
            let count=max(1,values.count), w=size.width/CGFloat(count)
            let markPeak=max(1,m.result?.marks.max() ?? 1)
            if let from=m.cycle,m.duration>0 {
                let x=size.width*from/m.duration
                let region=CGRect(x:x,y:0,width:min(size.width-x,8*size.width/m.duration),height:size.height)
                ctx.fill(Path(region),with:.color(mint.opacity(0.15)))
                ctx.stroke(Path(region),with:.color(mint.opacity(0.65)),lineWidth:1)
            }
            for (i,v) in values.enumerated() {
                if let marks=m.result?.marks,marks.count==200,marks[i]>0 {
                    let amount=Double(marks[i])/Double(markPeak)
                    ctx.fill(Path(CGRect(x:CGFloat(i)*w,y:0,width:w,height:4)),with:.color(.orange.opacity(0.17+0.83*sqrt(amount))))
                }
                let h=max(2,size.height*min(1,CGFloat(v)))
                let rect=CGRect(x:CGFloat(i)*w,y:(size.height-h)/2,width:max(1,w-1),height:h)
                ctx.fill(Path(roundedRect:rect,cornerRadius:1),with:.color(Double(i)/Double(count)<m.time/max(0.01,m.duration) ? mint : .white.opacity(0.44)))
            }
        }.frame(height:62).contentShape(Rectangle()).overlay {
            GeometryReader { geo in
                Color.clear.contentShape(Rectangle()).gesture(DragGesture(minimumDistance:0).onChanged { value in
                    m.seek(min(1,max(0,value.location.x/geo.size.width))*m.duration)
                })
            }
        }
    }
    var body:some View {
        VStack(spacing:13) {
            HStack {
                Image(systemName:"waveform").foregroundStyle(mint)
                Text("Clearwave").font(.title3.bold())
                Text("2.0").font(.caption.weight(.medium)).foregroundStyle(mint)
                Spacer()
                Button("Открыть файл…"){m.choose()}.keyboardShortcut("o").disabled(m.busy)
            }
            Picker("",selection:Binding(get:{m.mode},set:{m.switchMode($0)})) {
                    Text("Мастеринг").tag(4)
                    Text("Базовый").tag(0)
                    Text("Расширенный").tag(1)
                    Text("Нейросеть").tag(2)
                    Text("Глубокая реставрация").tag(3)
                }.labelsHidden().pickerStyle(.segmented).disabled(m.busy)
            VStack(spacing:12) {
                if let info=m.result {
                    HStack(spacing:12) {
                        if let art=m.cover {Image(nsImage:art).resizable().scaledToFill().frame(width:48,height:48).clipShape(RoundedRectangle(cornerRadius:7))}
                        VStack(alignment:.leading,spacing:4) {
                            Text(m.src?.lastPathComponent ?? "").lineLimit(1).truncationMode(.middle).font(.headline)
                            Text("\(String(info.rate)) Гц  •  "+(info.channels==2 ? "Стерео" : "Моно")).foregroundStyle(.secondary)
                        }
                        Spacer()
                    }
                    waveform
                    HStack {
                        Button {m.toggle()} label:{Image(systemName:m.playing ? "pause.fill":"play.fill").frame(width:30)}.keyboardShortcut(.space,modifiers:[])
                        Text(stamp(m.time)+" / "+stamp(m.duration)).monospacedDigit()
                        Spacer()
                        if m.mode==4 {
                            CompareControls(m:m)
                        } else {
                        Toggle("Сравнять RMS",isOn:$m.match).toggleStyle(.checkbox).help("Выровнять среднеквадратичные уровни при прослушивании. Экспорт не меняется.")
                        Picker("",selection:Binding(get:{m.before},set:{m.select($0)})) {
                            Text("Оригинал").tag(true)
                            Text(m.mode==3 && m.apolloSeconds==nil ? "Предыдущая" : "Обработка").tag(false)
                        }.labelsHidden().pickerStyle(.segmented).frame(width:218)
                        }
                    }
                } else {
                    Spacer()
                    Image(systemName:"arrow.down.doc").font(.system(size:36)).foregroundStyle(mint)
                    Text(m.src?.lastPathComponent ?? "Перетащите сюда трек").font(.title3.bold()).lineLimit(1)
                    Text("M4A    •    MP4    •    MP3    •    WAV    •    FLAC    •    AIFF").foregroundStyle(.secondary)
                    Spacer()
                }
            }.disabled(m.busy).padding(18).frame(maxWidth:.infinity).frame(height:205)
            .background(mint.opacity(m.hover ? 0.16 : 0.045),in:RoundedRectangle(cornerRadius:18))
            .overlay(RoundedRectangle(cornerRadius:18).strokeBorder(mint.opacity(m.hover ? 1:0.38),style:StrokeStyle(lineWidth:1,dash:m.result==nil ? [6,5]:[])))
            VStack(spacing:12) {
                if m.mode==4 {
                    MasterPanel(m:m)
                } else if m.mode==3 {
                    VStack(alignment:.leading,spacing:14) {
                        HStack {
                            Label("Apollo",systemImage:"waveform").font(.title2.bold())
                            Spacer()
                            Text("Локально   •   Apple Metal").foregroundStyle(mint)
                        }
                        Text("Восстановление деталей после сжатия. Модель может изменить тембр голоса и инструментов. Сравните с оригиналом перед экспортом.").fixedSize(horizontal:false,vertical:true)
                        HStack {
                            Text("Доля Apollo")
                            Slider(value:$m.restoration,in:0...1,step:0.01)
                            Text("\(Int((m.restoration*100).rounded()))%").foregroundStyle(mint).monospacedDigit()
                            Button("Сбросить"){m.restoration=0.65}
                        }
                        HStack {
                            if let sec=m.apolloSeconds {Text(String(format:"Первый проход • %.1f с",sec))}
                            else {Text("Первый проход может занять несколько минут.")}
                            Spacer()
                            Text("Оригинал • \(Int(((1-m.restoration)*100).rounded()))%")
                        }.font(.caption).foregroundStyle(.secondary)
                        if m.apolloSeconds == nil {
                            Toggle("Щадящий режим",isOn:$m.eco).toggleStyle(.checkbox)
                            Text("Увеличивает паузы между блоками. Обработка займёт больше времени.").font(.caption).foregroundStyle(.secondary)
                        } else {
                            Text("Долю обработки можно менять без повторного запуска сети.").font(.caption).foregroundStyle(.secondary)
                        }
                    }.padding(17).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
                } else if m.mode==2 {
                    VStack(alignment:.leading,spacing:15) {
                        HStack {
                            Label("Нейросеть",systemImage:"waveform.badge.magnifyingglass").font(.title3.bold())
                            Spacer()
                            Text("Локально   •   CPU   •   Бета").foregroundStyle(mint)
                        }
                        Text("Ищет узкие свистящие призвуки от 4,1 до 15 кГц. Может затронуть флейту, синтезаторы и тарелки. Сравните с оригиналом.").fixedSize(horizontal:false,vertical:true)
                        HStack {
                            Text("Ослабление")
                            Slider(value:$m.strength,in:0...1)
                            Text("\(Int((m.strength*100).rounded()))%").monospacedDigit().foregroundStyle(mint)
                            Button("Сбросить"){m.strength=0.55}
                        }
                        HStack {
                            let hits=m.result?.marks.reduce(0,+) ?? 0
                            let seconds=Double(hits)*512/Double(m.result?.rate ?? 48000)
                            Image(systemName:"circle.fill").font(.caption2).foregroundStyle(.orange)
                            Text(hits>0 ? String(format:"Подозрительные фрагменты • ≈ %.1f с",seconds) : (m.result==nil ? "Загрузите трек для анализа" : "Нет отмеченных фрагментов"))
                            Spacer()
                            Button("К самому заметному"){m.jump()}.disabled(hits==0)
                        }
                        Text("Оранжевые отметки над волной показывают срабатывания детектора.").font(.caption).foregroundStyle(.secondary)
                    }.padding(17).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
                } else if m.advanced {
                    HStack {
                        Text("Динамический эквалайзер").font(.title3.bold())
                        Spacer()
                        Button {if let r=m.result {m.knobs=r.suggested;m.changed()}} label:{
                            Label("Автонастройка",systemImage:"wand.and.stars")
                        }.disabled(m.result==nil)
                    }
                    HStack(spacing:4) {
                        ForEach(0..<5,id: \.self) { i in
                            Dial(label:["Суббас","Мутность","Резкость","Сибилянты","Звон"][i],
                                 frequency:["29 Гц","310 Гц","3,4 кГц","6,8 кГц","11,2 кГц"][i],
                                 value:$m.knobs.depth[i],suggested:m.result?.suggested.depth[i] ?? 0)
                        }
                    }.padding(.vertical,10).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
                    HStack {
                        Text("Чувствительность")
                        Slider(value:$m.knobs.sensitivity,in:0...1)
                        Text("\(Int(m.knobs.sensitivity*100))%").monospacedDigit()
                    }
                    Text(m.result==nil ? "При загрузке трека настройки подберутся автоматически." : "Тяните ручки вверх или вниз во время прослушивания. Двойной щелчок вернёт автовыбор.")
                        .font(.caption).foregroundStyle(.secondary)
                } else {
                HStack {
                    Text("Коррекция").font(.title3.bold())
                    Spacer()
                    Button("Сбросить"){m.controls=Controls()}.buttonStyle(.plain).foregroundStyle(.secondary)
                }
                HStack(spacing:12) {
                    control("Сибилянты","Смягчить резкие «с» и «ш»",$m.controls.hiss)
                    control("Металлический верх","Приглушить звон и шорох тарелок",$m.controls.sheen)
                }
                HStack(spacing:12) {
                    control("Мутная середина","Уменьшить гул в районе 310 Гц",$m.controls.mud)
                    control("Суббас","Ослабить рокот ниже 32 Гц",$m.controls.rumble)
                }
                }
            }.disabled(m.busy)
            HStack {
                VStack(alignment:.leading,spacing:5) {
                    Text(m.status).lineLimit(2).help(m.status)
                    if m.busy {ProgressView(value:m.amount).frame(width:200)}
                    else {Text("MP3  •  320 кбит/с  •  С обложкой и тегами").font(.caption).foregroundStyle(.secondary)}
                }
                Spacer()
                if m.rendering != nil {
                    Button("Остановить") {m.rendering?.cancel()}
                    Text("\(Int(m.amount*100))%").monospacedDigit()
                }
                Button(m.dirty ? (m.mode==4 ? "Собрать мастер" : m.advanced ? "Повторить" : m.mode==3 && m.apolloSeconds==nil ? "Запустить Apollo" : "Применить") : "Сохранить MP3…") {
                    if m.dirty {m.process()} else {m.save()}
                }.buttonStyle(.borderedProminent).tint(mint).foregroundStyle(.black).controlSize(.large).disabled(m.src==nil || m.busy)
            }
        }.padding(20).frame(width:780).background(Color(red:0.066,green:0.079,blue:0.123)).preferredColorScheme(.dark).tint(mint)
        .onChange(of:m.master) {m.masterChanged()}
        .onChange(of:m.restoration) {m.changed()}
        .onChange(of:m.strength) {m.changed()}
        .onChange(of:m.controls) {m.changed()}
        .onChange(of:m.knobs) {m.changed()}
        .onChange(of:m.match) {m.balance()}
        .dropDestination(for:URL.self) {urls,_ in
            guard let url=urls.first,!m.busy else {return false}
            m.load(url);return true
        } isTargeted:{m.hover=$0}
        .onReceive(Timer.publish(every:0.1,on:.main,in:.common).autoconnect()) {_ in
            m.tick()
        }
        .onAppear {NSApp.activate(ignoringOtherApps:true); if let path=CommandLine.arguments.dropFirst().first,path.hasPrefix("/") {m.load(URL(fileURLWithPath:path))}}
    }
}
final class Delegate:NSObject,NSApplicationDelegate {
    func applicationShouldTerminateAfterLastWindowClosed(_ sender:NSApplication)->Bool {true}
    func applicationWillTerminate(_ notification:Notification) {try? FileManager.default.removeItem(at:dir)}
}
@main struct Clearwave:App {
    @NSApplicationDelegateAdaptor(Delegate.self) var delegate
    var body: some Scene {
        Window("Clearwave",id:"main"){Panel()}.windowResizability(.contentSize).windowStyle(.hiddenTitleBar)
    }
}
