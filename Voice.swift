import AVFoundation
import Foundation

struct VoiceSettings:Equatable {
    var room=0.82, echo=0.54, noise=0.72, rumble=0.37, clarity=0.42, deEss=0.40, level=0.65
    static let names=["Авто","Зал","Смартфон","Студия","Подкаст"]
    static func preset(_ index:Int,_ analysis:VoiceInfo?)->Self {
        switch index {
        case 0: return analysis?.suggested ?? Self()
        case 2: return Self(room:0.43,echo:0.35,noise:0.58,rumble:0.70,clarity:0.26,deEss:0.55,level:0.51)
        case 3: return Self(room:0.10,echo:0,noise:0.20,rumble:0.32,clarity:0.12,deEss:0.31,level:0.36)
        case 4: return Self(room:0.32,echo:0.2,noise:0.50,rumble:0.48,clarity:0.33,deEss:0.5,level:0.76)
        default:return Self()
        }
    }
}

struct VoiceInfo {
    let dry,room,filtered:URL
    let echo:VoiceEcho?
    let suggested:VoiceSettings
    let focus:Double
    var folder:URL {dry.deletingLastPathComponent()}
}
private let voiceFormat=AVAudioFormat(standardFormatWithSampleRate:48000,channels:1)!
private func voiceWriter(_ path:URL) throws -> AVAudioFile {
    try AVAudioFile(forWriting:path,settings:voiceFormat.settings.merging([AVLinearPCMIsNonInterleaved:false]){_,new in new})
}
enum VoiceError:LocalizedError {
    case missing, failed, length
    var errorDescription:String? {
        switch self {
        case .missing:return "В сборке нет DeepFilterNet. Проверьте комплектность приложения."
        case .failed:return "DeepFilterNet не смог обработать запись. Проверьте свободное место."
        case .length:return "Не удалось синхронизировать дорожки речи."
        }
    }
}

// A file read may stop at an internal packet boundary.
private func readVoice(_ source:AVAudioFile,_ dest:AVAudioPCMBuffer,_ count:Int) throws {
    try source.read(into:dest,frameCount:AVAudioFrameCount(count))
    if Int(dest.frameLength)==count {return}
    guard let part=AVAudioPCMBuffer(pcmFormat:source.processingFormat,frameCapacity:16384) else {throw VoiceError.length}
    while Int(dest.frameLength)<count {
        let start=Int(dest.frameLength)
        try source.read(into:part,frameCount:AVAudioFrameCount(min(count-start,16384)))
        guard part.frameLength>0 else {throw VoiceError.length}
        dest.frameLength+=part.frameLength
        (dest.floatChannelData![0]+start).update(from:part.floatChannelData![0],count:Int(part.frameLength))
    }
}

// Use overlapping windows. The CLI loads each input in memory, and -D removes
// the algorithmic delay from the start, so supply extra samples at both ends.
private func filterVoice(_ input:URL,_ dest:URL,_ helper:URL,_ progress:(Double)->Void) throws {
    let fm=FileManager.default
    guard fm.isExecutableFile(atPath:helper.path) else {throw VoiceError.missing}
    let root=input.deletingLastPathComponent(), work=root.appendingPathComponent("parts")
    try fm.createDirectory(at:work,withIntermediateDirectories:true)
    defer {try? fm.removeItem(at:work)}
    let clip=work.appendingPathComponent("voice.wav"), enhanced=work.appendingPathComponent("out/voice.wav")
    let reader=try AVAudioFile(forReading:input), out=try voiceWriter(dest)
    let block=48000*40, history=48000, overlap=12000, pad=4800
    let size=AVAudioFrameCount(block+history+overlap+pad)
    guard let buffer=AVAudioPCMBuffer(pcmFormat:voiceFormat,frameCapacity:size),
          let samples=buffer.floatChannelData?[0] else {throw AudioError.unsupported}
    var start=0, previous=[Float](repeating:0,count:overlap)
    while start<Int(reader.length) {
        try Task.checkCancellation()
        let n=min(block,Int(reader.length)-start), lead=min(start,history)
        let extra=min(overlap,Int(reader.length)-start-n)
        let actual=lead+n+extra
        reader.framePosition=Int64(start-lead)
        try readVoice(reader,buffer,actual)
        guard Int(buffer.frameLength)==actual else {throw VoiceError.length}
        buffer.frameLength+=AVAudioFrameCount(pad)
        for i in actual..<actual+pad {samples[i]=0}
        try voiceWriter(clip).write(from:buffer)
        let process=Process()
        process.executableURL=helper
        process.arguments=["-D","-o",enhanced.deletingLastPathComponent().path,clip.path]
        process.qualityOfService = .utility
        process.standardOutput=FileHandle.nullDevice
        process.standardError=FileHandle.nullDevice
        try process.run()
        while process.isRunning {
            if Task.isCancelled {process.terminate();process.waitUntilExit();throw CancellationError()}
            Thread.sleep(forTimeInterval:0.04)
        }
        guard process.terminationStatus==0 else {throw VoiceError.failed}
        let clean=try AVAudioFile(forReading:enhanced)
        clean.framePosition=Int64(lead)
        try readVoice(clean,buffer,n+extra)
        guard Int(buffer.frameLength)==n+extra else {throw VoiceError.length}
        if start>0 {
            for i in 0..<min(n,overlap) {
                let t=Float(i)/Float(overlap)
                samples[i]=previous[i]+t*(samples[i]-previous[i])
            }
        }
        for i in 0..<extra {previous[i]=samples[n+i]}
        buffer.frameLength=AVAudioFrameCount(n)
        try out.write(from:buffer)
        start+=n
        progress(Double(start)/Double(reader.length))
    }
}

func prepareVoice(_ input:URL,_ folder:URL,_ helper:URL,_ progress:(String,Double)->Void) throws -> ResultFile {
    let root=folder.appendingPathComponent(UUID().uuidString)
    let fm=FileManager.default
    try fm.createDirectory(at:root,withIntermediateDirectories:true)
    var complete=false
    defer {if !complete {try? fm.removeItem(at:root)}}
    let dry=root.appendingPathComponent("mono.wav"), room=root.appendingPathComponent("room.wav"), filtered=root.appendingPathComponent("filtered.wav")
    progress("Готовлю запись речи…",0)
    try ffmpeg(["-i",input.path,"-map","0:a:0","-map_metadata","-1","-ac","1","-ar","48000","-c:a","pcm_f32le",dry.path])
    try Task.checkCancellation()
    try voiceRoom(dry,room){progress("Ослабляю отражения зала…",0.04+0.43*$0)}
    progress("Ищу повторяющееся эхо…",0.47)
    let echo=try findVoiceEcho(room)
    try filterVoice(room,filtered,helper){progress("Очищаю речь от шума…",0.49+0.45*$0)}
    let files=try [dry,room,filtered].map{try AVAudioFile(forReading:$0)}, length=files[0].length
    guard length>0, files.allSatisfy({$0.length==length}) else {throw VoiceError.length}
    let buffers=files.map{AVAudioPCMBuffer(pcmFormat:$0.processingFormat,frameCapacity:24000)!}
    var bars=[Float](repeating:0,count:200), count:Int64=0
    var peak:Float=0, total=0.0, diff=0.0, noise=0.0, best=0.0, focus=0.0
    var recent=[Double](repeating:0,count:16), running=0.0, part=0
    while count<length {
        try Task.checkCancellation()
        for k in files.indices {try readVoice(files[k],buffers[k],min(24000,Int(length-count)))}
        let n=Int(buffers[0].frameLength)
        guard n>0,buffers.allSatisfy({Int($0.frameLength)==n}) else {throw VoiceError.length}
        let a=buffers[0].floatChannelData![0], b=buffers[1].floatChannelData![0], c=buffers[2].floatChannelData![0]
        var energy=0.0,reduction=0.0,residual=0.0
        for i in 0..<n {
            let x=a[i], d=x-b[i], r=b[i]-c[i]
            guard x.isFinite,d.isFinite,r.isFinite else {throw AudioError.unsupported}
            let bin=Int((count+Int64(i))*200/length)
            bars[bin]=max(bars[bin],abs(x));peak=max(peak,abs(x))
            energy+=Double(x*x);reduction+=Double(d*d);residual+=Double(r*r)
        }
        count+=Int64(n)
        total+=energy;diff+=reduction;noise+=residual
        // Rank eight-second passages by audible change, discounting silence.
        let score=(reduction+0.3*residual)/sqrt(energy+0.1)
        running+=score-recent[part%16];recent[part%16]=score;part+=1
        if running>best {best=running;focus=max(0,Double(count)/48000-8)}
        progress("Подбираю настройки…",0.94+0.06*Double(count)/Double(length))
    }
    var suggested=VoiceSettings()
    suggested.room=min(0.86,max(0.08,sqrt(diff/(total+1e-8))*2.0))
    suggested.noise=min(0.75,max(0.12,sqrt(noise/(total+1e-8))*1.65))
    if peak>0 {bars=bars.map{$0/peak}}
    let info=VoiceInfo(dry:dry,room:room,filtered:filtered,echo:echo,suggested:suggested,focus:focus)
    complete=true
    return ResultFile(url:filtered,bars:bars,peak:Double(peak),rate:48000,channels:1,gain:1,suggested:Advanced(),previewRatio:1,voice:info)
}

// Both preview and export use the same timed mono tracks and signal path.
// Read small blocks instead of retaining a lecture's samples in memory.
private final class VoiceReader {
    private let files:[AVAudioFile], buffers:[AVAudioPCMBuffer]
    private var tone=VoiceTone(), echo:VoiceEchoFilter
    private var previous:VoiceSettings?
    private var dryAmount:Float=0, deltaAmount:Float=0, matchGain:Float=1
    private var dryPower=0.0, processedPower=0.0
    var length:Int64 {files[0].length}
    var position:Int64 {files[0].framePosition}
    init(_ info:VoiceInfo,_ start:Int64=0) throws {
        files=try [info.dry,info.room,info.filtered].map{try AVAudioFile(forReading:$0)}
        buffers=files.map{AVAudioPCMBuffer(pcmFormat:$0.processingFormat,frameCapacity:16384)!}
        echo=VoiceEchoFilter(info.echo)
        if start>0 {for file in files {file.framePosition=start}}
    }
    func read(_ settings:VoiceSettings,_ frames:Int=16384,_ monitor:Int=1,_ match:Bool=false) throws -> AVAudioPCMBuffer {
        let n=min(frames,Int(length-position))
        guard n>0,let result=AVAudioPCMBuffer(pcmFormat:voiceFormat,frameCapacity:AVAudioFrameCount(n)) else {throw VoiceError.length}
        for i in 0..<3 {
            try readVoice(files[i],buffers[i],n)
            guard Int(buffers[i].frameLength)==n else {throw VoiceError.length}
        }
        let a=buffers[0].floatChannelData![0], b=buffers[1].floatChannelData![0], c=buffers[2].floatChannelData![0]
        let out=result.floatChannelData![0], old=previous ?? settings
        let dry:Float=monitor==0 ? 1:0, delta:Float=monitor==2 ? 1:0
        if previous==nil {dryAmount=dry;deltaAmount=delta}
        let target=match ? Float(min(1.6,max(0.5,sqrt((processedPower+1e-7)/(dryPower+1e-7))))) : 1
        var px=0.0,py=0.0
        for i in 0..<n {
            let t=min(1,Double(i+1)/480)
            let room=Float(old.room+t*(settings.room-old.room)), noise=Float(old.noise+t*(settings.noise-old.noise))
            let x=a[i], cleaned=x+room*(b[i]-x)+noise*(c[i]-b[i])
            let direct=echo.process(cleaned,old.echo+t*(settings.echo-old.echo))
            let y=tone.process(direct,settings)
            px+=Double(x*x);py+=Double(y*y)
            dryAmount+=(dry-dryAmount)*0.004
            deltaAmount+=(delta-deltaAmount)*0.004
            matchGain+=(target-matchGain)*0.0002
            let sample=y+dryAmount*(x*matchGain-y)+deltaAmount*(x-direct-y)
            out[i]=max(-1,min(1,sample))
        }
        let coeff=min(1,Double(n)/24000)
        dryPower+=coeff*(px/Double(n)-dryPower);processedPower+=coeff*(py/Double(n)-processedPower)
        previous=settings
        result.frameLength=AVAudioFrameCount(n)
        return result
    }
}

func exportVoice(_ info:VoiceInfo,_ settings:VoiceSettings,_ url:URL,_ progress:(Double)->Void) throws {
    let source=try VoiceReader(info)
    let out=try AVAudioFile(forWriting:url,settings:[AVFormatIDKey:kAudioFormatLinearPCM,AVSampleRateKey:48000,AVNumberOfChannelsKey:1,AVLinearPCMBitDepthKey:24,AVLinearPCMIsFloatKey:false,AVLinearPCMIsBigEndianKey:false,AVLinearPCMIsNonInterleaved:false])
    var last = -1
    while source.position<source.length {
        try Task.checkCancellation()
        try out.write(from:source.read(settings))
        let percent=Int(100*source.position/source.length)
        if percent != last {last=percent;progress(Double(percent)/100)}
    }
}

// Fill a short queue off the audio callback. A generation invalidates pending
// completions after a seek or stop. No audio device is opened until Play.
@MainActor final class VoicePlayer {
    private let info:VoiceInfo, engine=AVAudioEngine(), node=AVAudioPlayerNode()
    private var reader:VoiceReader?
    private var generation=0, queued=0
    private(set) var position=0.0, running=false
    var settings:VoiceSettings
    var monitor=1,match=true
    var failed:String?
    init(_ info:VoiceInfo,_ settings:VoiceSettings) {
        self.info=info;self.settings=settings
        engine.attach(node);engine.connect(node,to:engine.mainMixerNode,format:voiceFormat)
    }
    func pause() {
        generation+=1;queued=0;running=false
        node.stop();engine.pause();reader=nil
    }
    private func fill() throws {
        guard let reader else {return}
        let id=generation
        while queued<4 && reader.position<reader.length {
            let block=try reader.read(settings,1536,monitor,match)
            let next=Double(reader.position)/48000
            queued+=1
            node.scheduleBuffer(block,completionCallbackType:.dataPlayedBack){[weak self] _ in
                DispatchQueue.main.async {
                    guard let self,id==self.generation else {return}
                    self.queued-=1;self.position=next
                    do {try self.fill()} catch {self.failed=error.localizedDescription;self.pause()}
                }
            }
        }
        if queued==0 {pause()}
    }
    func seek(_ t:Double) throws {
        let resume=running
        pause();position=max(0,t)
        if resume {try play()}
    }
    func play() throws {
        failed=nil
        do {
            let length=try AVAudioFile(forReading:info.dry).length
            if (position*48000).rounded()>=Double(length) {position=0}
            let start=Int64((position*48000).rounded()), warm=min(start,24000)
            let source=try VoiceReader(info,start-warm)
            var remaining=Int(warm)
            while remaining>0 {
                let n=min(remaining,8192)
                _=try source.read(settings,n,monitor,match);remaining-=n
            }
            reader=source
            try engine.start();running=true;try fill();node.play()
        } catch {pause();throw error}
    }
}
