import Foundation
import AVFoundation

struct MasterSettings:Equatable {
    var stems=false,voice:URL?,music:URL?
    var voiceDB=0.8,musicDB=0.0,deEss=0.25
    var cleanup=true,treble=0.34,whistle=0.40,focus=0
    var easyAudio=true, easy=EasySettings()
    var editorState:Data?
    var useEditor=false
    var fullState:Data? {useEditor ? editorState:nil}
    var equalize=true,autoEQ=true,uniform=true
    var manual=Advanced()
    var tone=0.30
    var reference:URL?
    var compress=true
    var mix=MixTuning(referenceAmount:0.35,ratio:1.35,thresholdDB:-16.0,attackMS:30,releaseMS:160)
    var drive=1.0,ceiling = -1.3
    var useCleanup:Bool {cleanup && (easyAudio ? (fullState != nil || easy.active) : (treble>0 || whistle>0))}
    var tuning:MixTuning {
        var t=mix
        t.eq=autoEQ ? nil : manual
        t.consistency=uniform ? tone : 0
        if !equalize {t.mid=0;t.side=0}
        if !compress {t.ratio=1}
        if reference==nil {t.referenceAmount=0}
        return t
    }
}
struct MasterInfo {
    let delta:URL?
    let deltaGain:Double
    let inputLU:Double
    let outputLU:Double
    let peakTP:Double
    let settings:MasterSettings
    let eq:Advanced
    var summary:String {String(format:"%.1f → %.1f LUFS   •   %.1f dBTP",inputLU,outputLU,peakTP)}
}

private func inspectMix(_ url:URL) throws -> (bars:[Float],peak:Double,rate:Int,channels:Int,length:Int64) {
    let file=try AVAudioFile(forReading:url)
    let f=file.processingFormat
    guard file.length>0, (1...2).contains(f.channelCount), f.sampleRate>=22050,
          let b=AVAudioPCMBuffer(pcmFormat:f,frameCapacity:32768),let x=b.floatChannelData else {throw AudioError.unsupported}
    var bars=[Float](repeating:0,count:200)
    let n=Int(f.channelCount)
    while file.framePosition<file.length {
        try Task.checkCancellation()
        let start=file.framePosition
        try file.read(into:b)
        guard b.frameLength>0 else {throw AudioError.unsupported}
        for j in 0..<Int(b.frameLength) {
            let i=Int((start+Int64(j))*200/file.length)
            let sample=max(abs(x[0][j]),abs(x[n-1][j]))
            guard sample.isFinite else {throw AudioError.unsupported}
            bars[i]=max(bars[i],sample)
        }
    }
    return (bars,Double(bars.max() ?? 0),Int(f.sampleRate),n,file.length)
}

// Subtract time-aligned waveforms at their original gain, before EQ or limiting.
private func removedAudio(_ a:URL,_ b:URL,_ delta:URL) throws -> Double {
    let left=try AVAudioFile(forReading:a),right=try AVAudioFile(forReading:b)
    let fmt=left.processingFormat
    guard fmt==right.processingFormat,left.length==right.length,
          let x=AVAudioPCMBuffer(pcmFormat:fmt,frameCapacity:16384),
          let y=AVAudioPCMBuffer(pcmFormat:fmt,frameCapacity:16384) else {throw AudioError.unsupported}
    var peak:Float=0
    while left.framePosition<left.length {
        try Task.checkCancellation()
        try left.read(into:x);try right.read(into:y)
        guard x.frameLength>0,x.frameLength==y.frameLength else {throw AudioError.unsupported}
        for c in 0..<Int(fmt.channelCount) {
            let p=x.floatChannelData![c],q=y.floatChannelData![c]
            for i in 0..<Int(x.frameLength) {peak=max(peak,abs(p[i]-q[i]))}
        }
    }
    left.framePosition=0;right.framePosition=0
    let gain:Float=min(15.84893,0.25/max(0.000001,peak))
    let out=try AVAudioFile(forWriting:delta,settings:[AVFormatIDKey:kAudioFormatLinearPCM,
        AVSampleRateKey:fmt.sampleRate,AVNumberOfChannelsKey:Int(fmt.channelCount),
        AVLinearPCMBitDepthKey:24,AVLinearPCMIsFloatKey:false,AVLinearPCMIsBigEndianKey:false,AVLinearPCMIsNonInterleaved:false])
    while left.framePosition<left.length {
        try Task.checkCancellation()
        try left.read(into:x);try right.read(into:y)
        guard x.frameLength>0,x.frameLength==y.frameLength else {throw AudioError.unsupported}
        for c in 0..<Int(fmt.channelCount) {
            let p=x.floatChannelData![c],q=y.floatChannelData![c]
            for i in 0..<Int(x.frameLength) {p[i]=(p[i]-q[i])*gain}
        }
        try out.write(from:x)
    }
    return 20*log10(Double(gain))
}

func makeMaster(_ input:URL,_ folder:URL,_ settings:MasterSettings,
                _ report:(String,Double)->Void) throws -> ResultFile {
    let fm=FileManager.default
    let taskDir=folder.appendingPathComponent(UUID().uuidString,isDirectory:true)
    try fm.createDirectory(at:taskDir,withIntermediateDirectories:true)
    let output=folder.appendingPathComponent(UUID().uuidString+".wav")
    let delta=folder.appendingPathComponent(UUID().uuidString+".wav")
    var ready=false
    defer {
        try? fm.removeItem(at:taskDir)
        if !ready {try? fm.removeItem(at:output);try? fm.removeItem(at:delta)}
    }
    func file(_ name:String)->URL {taskDir.appendingPathComponent(name+".wav")}
    report("Анализ исходника",0)
    let original=try inspectMix(input)
    let dry=try measureMaster(input)
    var signal=input
    var marks=[Int](),deltaGain=0.0
    let split=settings.stems
    let offset=split ? 0.53 : 0.06
    if split {
        let name=settings.voice==nil && settings.music==nil ? "Вокал и инструментал • UVR" : "Сведение дорожек"
        report(name,0.04)
        let mix=file("stems")
        try mixStems(input,mix,settings.voice,settings.music,settings.voiceDB,settings.musicDB,settings.deEss) {report(name,0.04+$0*(offset-0.04))}
        signal=mix
    }
    func step(_ label:String,_ p:Double) {report(label,offset+(1-offset)*p)}
    try Task.checkCancellation()
    if settings.useCleanup {
        let cleaned=file("clean")
        if settings.easyAudio {
            try EasyProcessor().render(signal,cleaned,settings.easy,state:settings.fullState) {
                step("EasyAudio · Исправление трека",$0*0.19)
            }
        } else {
            if settings.focus==2 && original.channels==1 {
                throw NSError(domain:"Clearwave",code:4,userInfo:[NSLocalizedDescriptionKey:"Для моно выберите «Весь микс». В моно канал Side отсутствует."])
            }
            marks=try suppress(signal,cleaned,settings.whistle,shimmer:settings.treble,focus:settings.focus) {
                step("Спектральная очистка",$0*0.19)
            }
        }
        deltaGain=try removedAudio(signal,cleaned,delta)
        signal=cleaned
    }
    try Task.checkCancellation()
    var reference:URL?
    if let url=settings.reference,settings.tuning.referenceAmount>0 {
        step("Подготовка референса",0.20)
        let r=file("reference")
        try decode(url,r)
        reference=r
    }
    let processed=file("tone")
    let eq=try masterDSP(signal,processed,reference,settings.tuning) {
        step($0<0.30 ? "Повторный анализ" : "Тембр, Mid/Side и динамика",0.22+0.38*$0)
    }
    step("Ограничение пиков",0.60)
    try finishMaster(processed,output,settings.drive,settings.ceiling) {
        step("Ограничение пиков",0.60+0.30*$0)
    }
    try Task.checkCancellation()
    step("Контроль громкости",0.91)
    let wet=try measureMaster(output)
    let result=try AVAudioFile(forReading:output)
    guard result.length==original.length, result.processingFormat.sampleRate==Double(original.rate),
          Int(result.processingFormat.channelCount)==original.channels else {
        throw NSError(domain:"Clearwave",code:5,userInfo:[NSLocalizedDescriptionKey:"Длина или формат мастера изменились. Проверьте исходные дорожки."])
    }
    let info=MasterInfo(delta:settings.useCleanup ? delta:nil,deltaGain:deltaGain,inputLU:dry.lufs,outputLU:wet.lufs,peakTP:wet.peak,settings:settings,eq:eq)
    let ratio=pow(10,(wet.lufs-dry.lufs)/20)
    try Task.checkCancellation()
    ready=true
    return ResultFile(marks:marks,url:output,bars:original.bars,peak:original.peak,rate:original.rate,channels:original.channels,
                      gain:1,suggested:eq,previewRatio:ratio.isFinite ? ratio:1,master:info)
}
