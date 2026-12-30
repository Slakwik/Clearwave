import AVFoundation

typealias Bands = SIMD8<Double>
struct Advanced:Equatable {
    var depth = [0.2,0.3,0.3,0.45,0.3]
    var sensitivity = 0.5
    var threshold = Bands(0.06,0.14,0.045,0.032,0.014,1,1,1)

}
struct Analyzer {
    var totals = Bands.zero
    var sum = 0.0
    var suggested:Advanced {
        var a = Advanced()
        for k in 0..<5 {
            let ratio = totals[k]/max(sum,1e-12)
            let relative = ratio/a.threshold[k]
            a.depth[k] = min(0.85,0.38*sqrt(relative))
            a.threshold[k] *= min(1.7,max(0.45,relative*1.12))
        }
        return a
    }
}
struct Bank {
    var sub,box,bite,ess,air:Filter
    init(_ r:Double) {
        sub=Filter(r,29,1.85); box=Filter(r,310,1.15); bite=Filter(r,3400,1.45)
        ess=Filter(r,6800,1.8); air=Filter(r,11200,1.12)
    }
    mutating func split(_ x:Double)->Bands {
        Bands(sub.run(x),box.run(x),bite.run(x),ess.run(x),air.run(x),0,0,0)
    }
}
struct Controls: Equatable {
    var eco=false
    var apollo:Double?
    var neural:Double?
    var advanced:Advanced?
    var hiss = 0.48, sheen = 0.36, mud = 0.27, rumble = 0.55
}
struct Filter {
    var b0,b1,b2,a1,a2: Double
    var u = 0.0, v = 0.0
    init(_ rate:Double,_ hz:Double,_ q:Double,_ kind:Int = 0) {
        let w = 2 * Double.pi * min(hz/rate,0.44), c = cos(w), a = sin(w)/(2*q), d = 1+a
        a1 = -2*c/d; a2 = (1-a)/d
        if kind == 0 { b0 = a/d; b1 = 0; b2 = -b0 }
        else { b0 = (1+c)/(2*d); b1 = -2*b0; b2 = b0 }
    }
    mutating func run(_ x:Double)->Double {
        let y = b0*x+u
        u = b1*x-a1*y+v; v = b2*x-a2*y
        return y
    }
}
struct Channel {
    var hp, low, high, ess:Filter
    init(_ r:Double) {
        hp = Filter(r,32,0.707,1)
        low = Filter(r,310,0.79)
        high = Filter(r,10400,0.65)
        ess = Filter(r,6600,1.55)
    }
}
struct ResultFile {
    var marks:[Int]=[]
    let url:URL
    let bars:[Float]
    let peak:Double
    let rate:Int
    let channels:Int
    let gain:Double
    let suggested:Advanced
    var previewRatio:Double
    var master:MasterInfo? = nil
    var voice:VoiceInfo? = nil
}
enum AudioError:LocalizedError {
    case unsupported
    var errorDescription:String? { "Нужен непустой моно- или стереофайл с частотой от 22,05 кГц." }
}
func render(_ input:URL,_ folder:URL,_ p:Controls,_ progress:(Double)->Void) throws -> ResultFile {
    if let mix=p.apollo {return try deep(input,folder,mix,p.eco,progress)}
    if let strength=p.neural {
        let interim=folder.appendingPathComponent(UUID().uuidString+".caf")
        defer {try? FileManager.default.removeItem(at:interim)}
        let marks=try suppress(input,interim,strength){progress($0*0.55)}
        var result=try render(interim,folder,Controls(hiss:0,sheen:0,mud:0,rumble:0)){progress(0.55+$0*0.45)}
        result.marks=marks
        return result
    }
    let src = try AVAudioFile(forReading:input)
    let f = src.processingFormat, r = f.sampleRate, n = Int(f.channelCount), length = src.length
    guard (1...2).contains(n), length>0, r>=22050, let buf = AVAudioPCMBuffer(pcmFormat:f,frameCapacity:16384), let data = buf.floatChannelData else {throw AudioError.unsupported}
    let tmp = folder.appendingPathComponent(UUID().uuidString+".caf")
    let out = folder.appendingPathComponent(UUID().uuidString+".wav")
    defer {try? FileManager.default.removeItem(at:tmp)}
    var filters = Array(repeating:Channel(r),count:n)
    var analysis = Analyzer(), banks = [Bank(r),Bank(r)]
    var parts = [Bands.zero,Bands.zero]
    var detector=EQDetector(r)
    let eq=EQTarget(p.advanced ?? Advanced())
    var outputEnergy=0.0
    var bars = Array(repeating:Float(0),count:200)
    var peak = 0.0, top = 0.0, power = 0.0, band = 0.0, reduction = 0.0
    let fast = 1-exp(-1/(r*0.003)), slow = 1-exp(-1/(r*0.075))
    var s = [0.0,0.0], base = s
    var writer:AVAudioFile? = try AVAudioFile(forWriting:tmp,settings:f.settings.merging([AVLinearPCMIsNonInterleaved:false]) { _,new in new })
    var count:Int64 = 0
    while count<length {
        try Task.checkCancellation()
        try src.read(into:buf,frameCount:AVAudioFrameCount(min(16384,length-count)))
        if buf.frameLength==0 {break}
        for i in 0..<Int(buf.frameLength) {
            var energy = 0.0, bright = 0.0
            let idx = Int(count*200/length)
            for c in 0..<n {
                let x = Double(data[c][i])
                guard x.isFinite else {throw AudioError.unsupported}
                bars[idx] = max(bars[idx],Float(abs(x)))
                peak = max(peak,abs(x))
                parts[c] = banks[c].split(x)

                if p.advanced != nil {continue}
                let y = x + p.rumble*(filters[c].hp.run(x)-x)
                base[c] = y - 0.45*p.mud*filters[c].low.run(y) - 0.55*p.sheen*filters[c].high.run(y)
                s[c] = filters[c].ess.run(y)
                energy += y*y; bright += s[c]*s[c]
            }
            let squares = parts[0]*parts[0]+parts[1]*parts[1]
            analysis.totals += squares
            let rawEnergy = Double(data[0][i])*Double(data[0][i]) + (n==2 ? Double(data[1][i])*Double(data[1][i]) : 0)
            analysis.sum += rawEnergy
            if p.advanced != nil {
                let cut=detector.next(squares,rawEnergy,eq)
                for c in 0..<n {
                    let y = Double(data[c][i]) - (parts[c]*cut).sum()
                    top = max(top,abs(y)); outputEnergy += y*y; data[c][i]=Float(y)
                }
                count += 1
                continue
            }
            power += fast*(energy-power); band += fast*(bright-band)
            let target = p.hiss * 0.68 * min(1,max(0,(band/(power+0.00001)-0.07)*5))
            reduction += (target-reduction)*(target>reduction ? fast : slow)
            for c in 0..<n {
                let y = base[c]-reduction*s[c]
                outputEnergy += y*y; top = max(top,abs(y)); data[c][i] = Float(y)
            }
            count += 1
        }
        try writer!.write(from:buf)
        progress(0.85*Double(count)/Double(length))
    }
    writer = nil
    guard count>0 else {throw AudioError.unsupported}
    let gain = 0.89125/max(0.89125,top)
    let reader = try AVAudioFile(forReading:tmp)
    let dest = try AVAudioFile(forWriting:out,settings:[AVFormatIDKey:kAudioFormatLinearPCM, AVSampleRateKey:r, AVNumberOfChannelsKey:n, AVLinearPCMBitDepthKey:24, AVLinearPCMIsFloatKey:false, AVLinearPCMIsBigEndianKey:false, AVLinearPCMIsNonInterleaved:false])
    while reader.framePosition<reader.length {
        try Task.checkCancellation()
        try reader.read(into:buf)
        if buf.frameLength==0 {break}
        for c in 0..<n {for i in 0..<Int(buf.frameLength) {data[c][i] *= Float(gain)}}
        try dest.write(from:buf)
        progress(0.85+0.15*Double(reader.framePosition)/Double(count))
    }
    return ResultFile(url:out,bars:bars,peak:peak,rate:Int(r),channels:n,gain:gain,suggested:analysis.suggested,previewRatio:gain*sqrt((outputEnergy+1e-12)/(analysis.sum+1e-12)))
}

func ffmpeg(_ args:[String]) throws {
    let proc = Process(), pipe = Pipe()
    proc.executableURL = URL(fileURLWithPath:"/opt/homebrew/bin/ffmpeg")
    proc.arguments = ["-nostdin","-v","error"] + args
    proc.standardError = pipe
    try proc.run()
    let msg = pipe.fileHandleForReading.readDataToEndOfFile()
    proc.waitUntilExit()
    if proc.terminationStatus != 0 {
        throw NSError(domain:"Clearwave",code:1,userInfo:[NSLocalizedDescriptionKey:String(decoding:msg.prefix(450),as:UTF8.self)])
    }
}
func decode(_ src:URL,_ dest:URL) throws {
    try ffmpeg(["-i",src.path,"-map","0:a:0","-map_metadata","-1","-c:a","pcm_f32le",dest.path])
}
func encode(_ wav:URL,_ source:URL,_ dest:URL) throws {
    try ffmpeg(["-i",wav.path,"-i",source.path,"-map","0:a:0","-map","1:v:disp:attached_pic?","-map_metadata","1","-map_metadata:s:a:0","1:s:a:0","-map_chapters","1","-metadata","major_brand=","-metadata","minor_version=","-metadata","compatible_brands=","-c:v","copy","-c:a","libmp3lame","-b:a","320k","-ar",String(Int(min(48000,max(32000,try AVAudioFile(forReading:wav).processingFormat.sampleRate)))),"-id3v2_version","3",dest.path])
}
