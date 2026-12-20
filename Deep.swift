import Foundation
import AVFoundation

func deep(_ input:URL,_ folder:URL,_ mix:Double,_ eco:Bool,_ progress:(Double)->Void) throws -> ResultFile {
    let source=try AVAudioFile(forReading:input)
    let n=source.processingFormat.channelCount,r=Int(source.processingFormat.sampleRate)
    guard n==1 || n==2,source.length>0,r>=22050 else {throw AudioError.unsupported}
    let temporary=folder.appendingPathComponent(UUID().uuidString)
    let raw=temporary.appendingPathExtension("raw")
    let wet=temporary.appendingPathExtension("f32")
    let mixed=temporary.appendingPathExtension("wav")
    let cache=input.appendingPathExtension("restored.wav")
    let fm=FileManager.default
    defer {for f in [raw,wet,mixed] {try? fm.removeItem(at:f)}}
    try Task.checkCancellation()
    if !fm.fileExists(atPath:cache.path) {
        try ffmpeg(["-i",input.path,"-ar","44100","-f","f32le",raw.path])
        let proc=Process(),pipe=Pipe()
        let root=Bundle.main.resourceURL!.appendingPathComponent("Apollo")
        let home=fm.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/Clearwave/runtime/bin/python")
        guard fm.isExecutableFile(atPath:home.path),fm.isReadableFile(atPath:root.appendingPathComponent("weights.pt").path) else {
            throw NSError(domain:"Clearwave",code:1,userInfo:[NSLocalizedDescriptionKey:"Для Apollo установите зависимости и подготовьте веса по инструкции в README, затем пересоберите приложение."])
        }
        proc.executableURL=home
        proc.arguments=["-B","-E","-s",root.appendingPathComponent("run.py").path,raw.path,wet.path,String(n),"mps",eco ? "eco" : "standard"]
        proc.qualityOfService = .utility
        proc.standardOutput=pipe
        proc.standardError=pipe
        let start=Date()
        try Task.checkCancellation()
        try proc.run()
        var log="",partial=""
        while true {
            let bytes=pipe.fileHandleForReading.availableData
            if Task.isCancelled {
                if proc.isRunning {proc.terminate()}
                proc.waitUntilExit()
                throw CancellationError()
            }
            if bytes.isEmpty {break}
            partial+=String(decoding:bytes,as:UTF8.self)
            while let k=partial.firstIndex(of:"\n") {
                let line=String(partial[..<k])
                if let p=Double(line),p>=0,p<=1 {progress(0.9*p)}
                else {log=String((log+line+"\n").suffix(1600))}
                partial.removeSubrange(...k)
            }
        }
        proc.waitUntilExit()
        print("Apollo worker",Date().timeIntervalSince(start),log)
        guard proc.terminationStatus==0,try fm.attributesOfItem(atPath:wet.path)[.size] as? Int == fm.attributesOfItem(atPath:raw.path)[.size] as? Int else {
            throw NSError(domain:"Apollo",code:1,userInfo:[NSLocalizedDescriptionKey:"Apollo • "+String(log.suffix(300))])
        }
        let staging=temporary.appendingPathExtension("tmp.wav")
        defer {try? fm.removeItem(at:staging)}
        try ffmpeg(["-f","f32le","-ar","44100","-ac",String(n),"-i",wet.path,"-af","aresample=\(r),apad,atrim=end_sample=\(source.length)","-c:a","pcm_f32le",staging.path])
        try fm.moveItem(at:staging,to:cache)
    }
    progress(0.91)
    try ffmpeg(["-i",input.path,"-i",cache.path,"-filter_complex","[0:a][1:a]amix=inputs=2:duration=first:weights='\(1-mix) \(mix)':normalize=0","-c:a","pcm_f32le",mixed.path])
    var result=try render(mixed,folder,Controls(hiss:0,sheen:0,mud:0,rumble:0)){progress(0.92+0.08*$0)}
    func energy(_ file:AVAudioFile) throws -> Double {
        guard let b=AVAudioPCMBuffer(pcmFormat:file.processingFormat,frameCapacity:32768),let x=b.floatChannelData else {throw AudioError.unsupported}
        var sum=0.0
        while file.framePosition<file.length {
            try file.read(into:b)
            if b.frameLength==0 {break}
            for c in 0..<Int(n) {for i in 0..<Int(b.frameLength) {sum+=Double(x[c][i]*x[c][i])}}
        }
        return sum
    }
    result.previewRatio=try sqrt((energy(AVAudioFile(forReading:result.url))+1e-10)/(energy(source)+1e-10))
    return result
}
