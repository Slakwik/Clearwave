import Foundation
import AVFoundation

// The CLAP adapter takes normalized parameter values. EasyAudio's Strength
// parameter spans 0…200%, the remaining percentage controls span 0…100%.
struct EasySettings: Equatable {
    var strength=0.88, detail=0.43, resonance=0.34, transient=0.64
    var clicks=0.46, sensitivity=0.44, masking=0.45, fill=0.12
    var sub=0.0, low=0.0, high=0.0, air=0.0
    var multi=false
    static let presets:[(name:String,settings:EasySettings)]=[
        ("Suno",EasySettings()),
        ("Бережно",EasySettings(strength:0.54,detail:0.22,resonance:0.19,transient:0.78,
                               clicks:0.18,sensitivity:0.28,masking:0.65,fill:0.08)),
        ("Сжатый MP3",EasySettings(strength:1.10,detail:0.64,resonance:0.22,transient:0.55,
                                  clicks:0.24,sensitivity:0.34,masking:0.30,fill:0.16,high:0.07,air:0.14,multi:true)),
        ("Щелчки вокала",EasySettings(strength:0.42,detail:0.24,resonance:0.12,transient:0.74,
                                     clicks:0.78,sensitivity:0.62,masking:0.50,fill:0.04)),
        ("Резонансы",EasySettings(strength:0,detail:0.30,resonance:0.76,transient:0.65,
                                 clicks:0,masking:0.20,fill:0))
    ]
    var resynth:Bool {sub>0 || low>0 || high>0 || air>0}
    var spectral:Bool {strength>0 || resonance>0}
    var active:Bool {spectral || clicks>0 || resynth}
    var arguments:[String] {
        let values:[(String,Double)]=[
            ("Clean On",spectral ? 1:0),("Resolution",multi ? 1:0),("Strength",strength/2),
            ("Detail",detail),("Transient",transient),("Res Depth",resonance),
            ("Masking",masking),("Hole Fill",fill),("De-Click On",clicks>0 ? 1:0),
            ("De-Click Amount",clicks),("De-Click Sensitivity",sensitivity),
            ("Resynthesis On",resynth ? 1:0),("Sub",sub),("Low Harmonics",low),
            ("High Harmonics",high),("Air",air),
            ("Motion On",0),("Shaper On",0),("Stereo / MS-EQ On",0),("Auto Gain (Out = In)",0)
        ]
        return values.map { $0.0+"="+String(min(1,max(0,$0.1))) }
    }
}

enum EasyError:LocalizedError {
    case unavailable, failed(String), mismatch
    var errorDescription:String? {
        switch self {
        case .unavailable: return "В сборке нет EasyAudio. Переустановите Clearwave или выберите очистку Clearwave."
        case .failed(let reason): return "Ошибка обработки в EasyAudio. "+reason
        case .mismatch: return "EasyAudio изменил длительность или формат записи."
        }
    }

    static func helperMessage(_ process:Process,log:URL)->String {
        // A crash log can end in an unrelated system diagnostic.
        if process.terminationReason == .uncaughtSignal {
            return "Процесс прерван сигналом \(process.terminationStatus)."
        }
        if let message=(try? String(contentsOf:log,encoding:.utf8))?.split(separator:"\n").last {
            return String(message.prefix(180))
        }
        return "Код ошибки \(process.terminationStatus)."
    }
}

struct EasyProcessor {
    let host:URL, plugin:URL
    init(bundle:URL=Bundle.main.bundleURL) {
        host=bundle.appendingPathComponent("Contents/Helpers/EasyHost")
        plugin=bundle.appendingPathComponent("Contents/PlugIns/EasyAudio.clap")
    }
    func render(_ input:URL,_ output:URL,_ settings:EasySettings,state:Data?=nil,_ progress:(Double)->Void) throws {
        let fm=FileManager.default
        guard fm.isExecutableFile(atPath:host.path),fm.fileExists(atPath:plugin.path) else {throw EasyError.unavailable}
        let source=try AVAudioFile(forReading:input)
        let channels=Int(source.processingFormat.channelCount), rate=Int(source.processingFormat.sampleRate)
        guard (1...2).contains(channels),source.length>0,rate>=22050 else {throw AudioError.unsupported}
        let bytes=source.length*Int64(channels)*4
        let scratch=output.deletingLastPathComponent().appendingPathComponent(UUID().uuidString)
        try fm.createDirectory(at:scratch,withIntermediateDirectories:false)
        defer {try? fm.removeItem(at:scratch)}
        let raw=scratch.appendingPathComponent("input.f32"), processed=scratch.appendingPathComponent("result.f32")
        let log=scratch.appendingPathComponent("progress"), errors=scratch.appendingPathComponent("errors")
        func assertLength(_ url:URL) throws {
            guard (try? fm.attributesOfItem(atPath:url.path)[.size] as? NSNumber)?.int64Value==bytes else {throw EasyError.mismatch}
        }
        try Task.checkCancellation()
        progress(0)
        try ffmpeg(["-i",input.path,"-map","0:a:0","-c:a","pcm_f32le","-f","f32le",raw.path])
        try assertLength(raw)
        try Task.checkCancellation()
        try Data().write(to:log);try Data().write(to:errors)
        let stdout=try FileHandle(forWritingTo:log), stderr=try FileHandle(forWritingTo:errors)
        defer {try? stdout.close();try? stderr.close()}
        let job=Process()
        job.executableURL=host
        var args=settings.arguments
        if let state {
            let path=scratch.appendingPathComponent("settings.clapstate")
            try state.write(to:path)
            args=["--state",path.path]
        }
        job.arguments=[plugin.path,raw.path,processed.path,String(rate),String(channels)]+args
        job.qualityOfService = .utility
        job.standardOutput=stdout;job.standardError=stderr
        try job.run()
        var last=0.0
        while job.isRunning {
            if Task.isCancelled {
                job.terminate()
                job.waitUntilExit()
                throw CancellationError()
            }
            if let line=(try? String(contentsOf:log,encoding:.utf8))?.split(separator:"\n").last,
               let value=Double(line),value>last,value<=1 {
                last=value;progress(0.03+0.93*value)
            }
            Thread.sleep(forTimeInterval:0.08)
        }
        try Task.checkCancellation()
        guard job.terminationReason == .exit, job.terminationStatus==0 else {
            throw EasyError.failed(EasyError.helperMessage(job,log:errors))
        }
        try assertLength(processed)
        try ffmpeg(["-f","f32le","-ar",String(rate),"-ac",String(channels),"-i",processed.path,"-c:a","pcm_f32le",output.path])
        let result=try AVAudioFile(forReading:output)
        guard result.length==source.length,result.processingFormat==source.processingFormat else {throw EasyError.mismatch}
        progress(1)
    }
}
