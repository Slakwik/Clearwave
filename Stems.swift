import Foundation
import AVFoundation

private enum StemFiles {
    static let home=FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/Clearwave")
    static let python=home.appendingPathComponent("runtime/bin/python")
    static let driver=home.appendingPathComponent("stems-ort/onnxruntime/__init__.py")
    static let script=Bundle.main.resourceURL!.appendingPathComponent("Stems/run.py")
    static let model=URL(fileURLWithPath:"/Applications/Ultimate Vocal Remover.app/Contents/Resources/models/MDX_Net_Models/UVR-MDX-NET-Inst_HQ_3.onnx")
    static func issue(_ text:String) -> NSError {
        NSError(domain:"Clearwave.Stems",code:1,userInfo:[NSLocalizedDescriptionKey:text])
    }
}
func canAutoSplit() -> Bool {
    let fm=FileManager.default
    return fm.isExecutableFile(atPath:StemFiles.python.path)
        && fm.isReadableFile(atPath:StemFiles.model.path)
        && fm.isReadableFile(atPath:StemFiles.script.path)
        && fm.isReadableFile(atPath:StemFiles.driver.path)
}

private func estimateBacking(_ input:URL, _ base:AVAudioFile, _ scratch:URL, _ progress:(Double)->Void) throws -> URL {
    let fm=FileManager.default
    let cache=input.appendingPathExtension("instrumental.wav")
    let rate=Int(base.processingFormat.sampleRate), channels=Int(base.processingFormat.channelCount)
    if fm.fileExists(atPath:cache.path) {
        if let file=try? AVAudioFile(forReading:cache), file.length==base.length,
           file.processingFormat==base.processingFormat,
           let originalTime=(try? input.resourceValues(forKeys:[.contentModificationDateKey]))?.contentModificationDate,
           let cacheTime=(try? cache.resourceValues(forKeys:[.contentModificationDateKey]))?.contentModificationDate,
           cacheTime>=originalTime {
            progress(1)
            return cache
        }
        try fm.removeItem(at:cache)
    }
    guard canAutoSplit() else {
        throw StemFiles.issue("Нужны локальная модель UVR Inst HQ 3 и ONNX Runtime. Можно выбрать готовые дорожки.")
    }
    let raw=scratch.appendingPathComponent("input.f32")
    let inst=scratch.appendingPathComponent("backing.f32")
    let temp=scratch.appendingPathComponent("backing.wav")
    try Task.checkCancellation()
    try ffmpeg(["-i",input.path,"-map","0:a:0","-ar","44100","-ac","2","-f","f32le",raw.path])
    try Task.checkCancellation()
    let worker=Process(),pipe=Pipe()
    worker.executableURL=StemFiles.python
    worker.arguments=["-B","-E","-s",StemFiles.script.path,StemFiles.model.path,raw.path,inst.path]
    worker.qualityOfService = .utility
    worker.standardOutput=pipe
    worker.standardError=pipe
    try worker.run()
    var errors="", pending=""
    while true {
        let data=pipe.fileHandleForReading.availableData
        if Task.isCancelled {
            if worker.isRunning {worker.terminate()}
            worker.waitUntilExit()
            throw CancellationError()
        }
        if data.isEmpty {break}
        pending+=String(decoding:data,as:UTF8.self)
        while let k=pending.firstIndex(of:"\n") {
            let item=String(pending[..<k])
            pending.removeSubrange(...k)
            if let value=Double(item),(0...1).contains(value) {progress(0.95*value)}
            else {errors=String((errors+item+"\n").suffix(420))}
        }
    }
    worker.waitUntilExit()
    guard worker.terminationStatus==0,
          let written=try fm.attributesOfItem(atPath:inst.path)[.size] as? Int, written>0,
          written == (try fm.attributesOfItem(atPath:raw.path)[.size] as? Int) else {
        throw StemFiles.issue("UVR • Не удалось выделить инструментал. "+String((errors+pending).suffix(240)))
    }
    try Task.checkCancellation()
    try ffmpeg(["-f","f32le","-ar","44100","-ac","2","-i",inst.path,
                "-af","aresample=\(rate),apad,atrim=end_sample=\(base.length)",
                "-ac",String(channels),"-c:a","pcm_f32le",temp.path])
    try Task.checkCancellation()
    try fm.moveItem(at:temp,to:cache)
    progress(1)
    return cache
}

// Manual stems must start on the same downbeat as the source, including leading silence.
private func importStem(_ url:URL,_ dest:URL,_ base:AVAudioFile) throws -> URL {
    try Task.checkCancellation()
    let format=base.processingFormat
    try ffmpeg(["-i",url.path,"-map","0:a:0","-map_metadata","-1","-ar",String(Int(format.sampleRate)),
                "-ac",String(format.channelCount),"-c:a","pcm_f32le",dest.path])
    let file=try AVAudioFile(forReading:dest)
    guard file.length>0,abs(file.length-base.length)<=Int64(0.25*format.sampleRate) else {
        throw StemFiles.issue("Проверьте длину дорожки «\(url.lastPathComponent)». Допускается разница до 0,25 с с исходником.")
    }
    return dest
}

private struct StemReader {
    let file:AVAudioFile
    let buf:AVAudioPCMBuffer
    init(_ url:URL,_ format:AVAudioFormat) throws {
        file=try AVAudioFile(forReading:url)
        guard file.processingFormat==format, let b=AVAudioPCMBuffer(pcmFormat:format,frameCapacity:16384)
        else {throw AudioError.unsupported}
        buf=b
    }
    func read(_ count:AVAudioFrameCount) throws -> UnsafePointer<UnsafeMutablePointer<Float>> {
        buf.frameLength=0
        if file.framePosition<file.length {try file.read(into:buf,frameCount:count)}
        guard let data=buf.floatChannelData else {throw AudioError.unsupported}
        if buf.frameLength<count {
            for c in 0..<Int(buf.format.channelCount) {
                for j in Int(buf.frameLength)..<Int(count) {data[c][j]=0}
            }
        }
        return data
    }
}

// One imported stem keeps the original as the sum; two imported stems replace it.
// Auto mode uses the estimated backing and derives voice = source − backing.
func mixStems(_ input:URL, _ destination:URL, _ vocal:URL?, _ backing:URL?,
              _ voiceDB:Double, _ musicDB:Double, _ deEss:Double, _ progress:(Double)->Void) throws {
    let file=try AVAudioFile(forReading:input)
    let f=file.processingFormat,n=Int(f.channelCount),r=f.sampleRate
    guard file.length>0,(1...2).contains(n),r>=22050 else {throw AudioError.unsupported}
    if let v=vocal,let b=backing,v.resolvingSymlinksInPath()==b.resolvingSymlinksInPath() {
        throw StemFiles.issue("Выберите разные файлы для вокала и инструментала.")
    }
    let fm=FileManager.default
    let scratch=input.deletingLastPathComponent().appendingPathComponent(UUID().uuidString,isDirectory:true)
    try fm.createDirectory(at:scratch,withIntermediateDirectories:false)
    defer {try? fm.removeItem(at:scratch)}
    progress(0)
    let auto=(vocal==nil && backing==nil)
    let a=try vocal.map {try importStem($0,scratch.appendingPathComponent("manual-voice.wav"),file)}
    let b=try backing.map {try importStem($0,scratch.appendingPathComponent("manual-music.wav"),file)}
    let start=auto ? 0.9 : 0.2
    let music=auto ? try estimateBacking(input,file,scratch){progress(start*$0)} : b
    progress(start)
    let voiceReader=try a.map {try StemReader($0,f)}
    let musicReader=try music.map {try StemReader($0,f)}
    let voiceAmp=pow(10,min(6,max(-12,voiceDB))/20),musicAmp=pow(10,min(6,max(-12,musicDB))/20)
    let amount=max(0,min(1,deEss))
    let out=scratch.appendingPathComponent("mix.wav")
    do {
        let writer=try AVAudioFile(forWriting:out,settings:f.settings.merging([AVLinearPCMIsNonInterleaved:false]){_,v in v})
        guard let buf=AVAudioPCMBuffer(pcmFormat:f,frameCapacity:16384),let data=buf.floatChannelData else {throw AudioError.unsupported}
        let attack=1-exp(-1/(r*0.0025)),release=1-exp(-1/(r*0.075))
        var filter=Array(repeating:Filter(r,6800,1.5),count:n)
        var env=0.0,noise=0.0,reduction=0.0
        var voice=SIMD2<Double>.zero,ess=voice
        while file.framePosition<file.length {
            try Task.checkCancellation()
            try file.read(into:buf,frameCount:AVAudioFrameCount(min(16384,file.length-file.framePosition)))
            guard buf.frameLength>0 else {throw AudioError.unsupported}
            let v=try voiceReader?.read(buf.frameLength)
            let m=try musicReader?.read(buf.frameLength)
            for i in 0..<Int(buf.frameLength) {
                var total=0.0,bright=0.0
                for c in 0..<n {
                    voice[c]=v != nil ? Double(v![c][i]) : Double(data[c][i])-Double(m![c][i])
                    ess[c]=filter[c].run(voice[c])
                    total+=voice[c]*voice[c]
                    bright+=ess[c]*ess[c]
                }
                env+=attack*(total-env)
                noise+=attack*(bright-noise)
                let target=amount*0.65*min(1,max(0,(noise/(env+1e-6)-0.07)*5))
                reduction+=(target>reduction ? attack : release)*(target-reduction)
                for c in 0..<n {
                    let sum=(v != nil && m != nil) ? voice[c]+Double(m![c][i]) : Double(data[c][i])
                    let y=sum*musicAmp+(voiceAmp-musicAmp)*voice[c]-voiceAmp*reduction*ess[c]
                    guard y.isFinite else {throw AudioError.unsupported}
                    data[c][i]=Float(y)
                }
            }
            try writer.write(from:buf)
            progress(start+(1-start)*Double(file.framePosition)/Double(file.length))
        }
    }
    try Task.checkCancellation()
    try fm.moveItem(at:out,to:destination)
}
