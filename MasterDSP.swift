import AVFoundation

/// Mid and Side scale the five dynamic EQ bands. The two tone controls apply
/// to the entire stereo image and do not change the compressor threshold.
struct MixTuning: Equatable {
    var eq: Advanced? = nil
    var mid = 1.0
    var side = 1.0
    var consistency = 0.0
    var referenceAmount = 0.0
    var ratio = 1.0
    var thresholdDB = -18.0
    var attackMS = 25.0
    var releaseMS = 160.0
}

private func limitMix(_ value: Double, _ lo: Double, _ hi: Double) -> Double {
    min(hi, max(lo, value))
}

// All filters run continuously across file blocks and section boundaries.
// A parallel bank allows smooth gain interpolation without moving any poles.
private struct ToneBank {
    static let centers = [65.0, 150, 350, 850, 2000, 4300, 7200, 11000]
    private var b = Bands.zero, a1 = Bands.zero, a2 = Bands.zero
    private var u = Bands.zero, v = Bands.zero

    init(_ rate: Double) {
        for (i, hz) in Self.centers.enumerated() where hz < rate*0.46 {
            let f = Filter(rate, hz, 1.20)
            b[i] = f.b0
            a1[i] = f.a1
            a2[i] = f.a2
        }
    }

    mutating func split(_ x: Double) -> Bands {
        let input = b * x
        let band = input + u
        u = v - a1 * band
        v = -input - a2 * band
        return band
    }
}

private struct ToneWindow {
    var power = 0.0
    var sums = Bands.zero
    var samples = 0

    var mean: Double { power / Double(max(1, samples)) }
    var fractions: Bands { sums / max(power, 1e-20) }
    mutating func add(_ p: Double, _ f: Bands) {
        power += p
        sums += f
        samples += 1
    }
}

private struct MasterProfile {
    var analysis = Analyzer()
    var total = ToneWindow()
    var windows: [ToneWindow] = []
    var duration = 0
}

private func masterRead(_ file: AVAudioFile, _ buf: AVAudioPCMBuffer) throws -> Int {
    try Task.checkCancellation()
    let remaining = file.length - file.framePosition
    try file.read(into: buf, frameCount: AVAudioFrameCount(min(remaining, Int64(buf.frameCapacity))))
    guard buf.frameLength > 0 else { throw AudioError.unsupported }
    return Int(buf.frameLength)
}

private func measureTimbre(_ url: URL, _ isReference: Bool, _ wantTone: Bool,
                           _ progress: (Double) -> Void) throws -> MasterProfile {
    let file = try AVAudioFile(forReading: url)
    let format = file.processingFormat, rate = format.sampleRate
    guard file.length > 0, rate >= 22050, (1...2).contains(format.channelCount),
          let chunk = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: 16384),
          let data = chunk.floatChannelData else { throw AudioError.unsupported }
    let stereo = format.channelCount == 2
    var profile = MasterProfile()
    profile.duration = Int(rate * 2)
    var left = Bank(rate), right = Bank(rate)
    var toneL = ToneBank(rate), toneR = ToneBank(rate)
    var window = ToneWindow()
    while file.framePosition < file.length {
        let n = try masterRead(file, chunk)
        for i in 0..<n {
            let x = Double(data[0][i]), y = stereo ? Double(data[1][i]) : 0
            guard x.isFinite, y.isFinite else { throw AudioError.unsupported }
            let p = x*x + y*y
            if !isReference {
                let a = left.split(x), b = stereo ? right.split(y) : .zero
                profile.analysis.totals += a*a + b*b
                profile.analysis.sum += p
            }
            if wantTone {
                let a = toneL.split(x), b = stereo ? toneR.split(y) : .zero
                let spectrum = a*a + b*b
                profile.total.add(p, spectrum)
                if !isReference {
                    window.add(p, spectrum)
                    if window.samples == profile.duration {
                        profile.windows.append(window)
                        window = ToneWindow()
                    }
                }
            }
        }
        progress(Double(file.framePosition) / Double(file.length))
    }
    if window.samples > 0 { profile.windows.append(window) }
    return profile
}

// Measure changes in shape, not gain. Skip bands with little support in
// either file, especially above the Nyquist limit of a lower-rate reference.
private func shapeDB(_ from: Bands, _ to: Bands, _ maxDB: Double) -> Bands {
    var db = Bands.zero, weights = Bands.zero
    for i in 0..<8 {
        let minPower = min(from[i], to[i])
        guard minPower > 1e-6 else { continue }
        weights[i] = min(1.0, minPower / 0.0001)
        db[i] = limitMix(10*log10(to[i] / from[i]), -8, 8)
    }
    let center = (db * weights).sum() / max(1.0, weights.sum())
    for i in 0..<8 {
        db[i] = weights[i] * limitMix((db[i] - center) * 0.45, -maxDB, maxDB)
    }
    return db
}

private func toneCurve(_ profile: MasterProfile, _ reference: MasterProfile?,
                       _ settings: MixTuning) -> [Bands] {
    guard !profile.windows.isEmpty else { return [.zero] }
    let target = profile.total.fractions
    var global = Bands.zero
    if let reference, reference.total.mean > 1e-9, profile.total.mean > 1e-9 {
        global = shapeDB(target, reference.total.fractions, 2.4)
               * limitMix(settings.referenceAmount, 0, 1)
    }
    let amount = limitMix(settings.consistency, 0, 1)
    let floor = max(1e-7, profile.total.mean * 0.0025)
    let corrections = profile.windows.map { w -> Bands in
        let reliability = min(1, Double(w.samples) / Double(profile.duration) * 2)
        let active = limitMix((w.mean / floor - 1) / 3, 0, 1)
        return shapeDB(w.fractions, target, 1.5) * (amount * active * reliability)
    }
    var curve: [Bands] = []
    for i in corrections.indices {
        let prev = corrections[max(0,i-1)], next = corrections[min(i+1,corrections.count-1)]
        let smooth = (prev + corrections[i]*2 + next) * 0.25
        var gain = Bands.zero
        for b in 0..<8 {
            let db = limitMix(global[b] + smooth[b], -3, 3)
            gain[b] = (pow(10, db / 20) - 1) * 0.75
        }
        curve.append(gain)
    }
    return curve
}

// One gain envelope for both channels preserves image position. A 6 dB
// soft knee and an RMS detector keep short isolated transients from pumping.
private struct MixCompressor {
    let threshold: Double, slope: Double, meter: Double, attack: Double, release: Double
    var power = 0.0, reduction = 0.0

    init(_ rate: Double, _ p: MixTuning) {
        threshold = limitMix(p.thresholdDB, -80, 6)
        slope = 1 - 1 / limitMix(p.ratio, 1, 50)
        meter = 1 - exp(-1 / (0.004*rate))
        attack = 1 - exp(-1000 / (rate * limitMix(p.attackMS, 0.1, 500)))
        release = 1 - exp(-1000 / (rate * limitMix(p.releaseMS, 5, 4000)))
    }
    mutating func gain(_ p: Double) -> Double {
        if slope == 0 { return 1 }
        power += (p - power) * meter
        let over = 10*log10(max(power, 1e-15)) - threshold
        let knee = max(0, over + 3)
        let target = slope * (over > 3 ? over : knee*knee / 12)
        reduction += (target - reduction) * (target > reduction ? attack : release)
        return exp(-reduction * (log(10.0)/20))
    }
}

private struct MixChannel {
    var bank: Bank, tone: ToneBank, detector: EQDetector
    init(_ rate: Double) {
        bank = Bank(rate)
        tone = ToneBank(rate)
        detector = EQDetector(rate)
    }
    mutating func process(_ sample: Double, _ eq: EQTarget, _ strength: Double,
                          _ curve: Bands, _ useTone: Bool, _ activity: Double) -> Double {
        var signal = sample
        if strength > 0 {
            let parts = bank.split(sample)
            var cut = detector.next(parts * parts, sample * sample, eq) * strength
            // These three upper filters overlap. Limit their combined
            // subtraction when several detectors reach full depth at once.
            let top = cut[2] + cut[3] + cut[4]
            if top > 0.8 {
                let scale = 0.8 / top
                cut[2] *= scale
                cut[3] *= scale
                cut[4] *= scale
            }
            signal -= (parts * cut).sum() * activity
        }
        if useTone { signal += (tone.split(signal) * curve).sum() * activity }
        return signal
    }
}

/// Input and reference are decoded audio. The result remains floating point
/// with its original channel count and sample rate for downstream limiting.
@discardableResult
func masterDSP(_ input: URL, _ destination: URL, _ reference: URL?,
               _ settings: MixTuning, _ progress: (Double) -> Void) throws -> Advanced {
    try Task.checkCancellation()
    guard input.standardizedFileURL != destination.standardizedFileURL,
          reference?.standardizedFileURL != destination.standardizedFileURL else {
        throw AudioError.unsupported
    }
    let compare = reference != nil && settings.referenceAmount > 0
    let useTone = compare || settings.consistency > 0
    let profile = try measureTimbre(input, false, useTone) { progress($0 * 0.30) }
    var goal: MasterProfile?
    if compare, let reference {
        goal = try measureTimbre(reference, true, true) { progress(0.30 + $0 * 0.15) }
    }
    let applied = settings.eq ?? profile.analysis.suggested
    guard applied.depth.count == 5 else { throw AudioError.unsupported }
    let eq = EQTarget(applied)
    let curve = toneCurve(profile, goal, settings)
    let file = try AVAudioFile(forReading: input)
    let f = file.processingFormat, rate = f.sampleRate, stereo = f.channelCount == 2
    guard let buf = AVAudioPCMBuffer(pcmFormat: f, frameCapacity: 16384),
          let data = buf.floatChannelData else { throw AudioError.unsupported }
    let wav: [String:Any] = [AVFormatIDKey:kAudioFormatLinearPCM, AVSampleRateKey:rate,
        AVNumberOfChannelsKey:Int(f.channelCount), AVLinearPCMBitDepthKey:32,
        AVLinearPCMIsFloatKey:true, AVLinearPCMIsBigEndianKey:false, AVLinearPCMIsNonInterleaved:false]
    let output = try AVAudioFile(forWriting: destination, settings: wav)
    var mid = MixChannel(rate), side = MixChannel(rate), compressor = MixCompressor(rate, settings)
    let ms = limitMix(settings.mid, 0, 1.5), ss = limitMix(settings.side, 0, 1.5)
    let activityCoeff = 1 - exp(-1 / (rate * 0.035))
    var energy = 0.0, index = 0
    let stride = profile.duration, half = stride / 2
    var gain = curve[0], step = Bands.zero
    let base = compare ? 0.45 : 0.30
    while file.framePosition < file.length {
        let n = try masterRead(file, buf)
        for i in 0..<n {
            let l = Double(data[0][i]), r = stereo ? Double(data[1][i]) : l
            let sum = (l + r) * 0.5, difference = (l - r) * 0.5
            energy += ((sum*sum + difference*difference) - energy) * activityCoeff
            let active = limitMix((energy - 1e-7) / 9.9e-6, 0, 1)
            if useTone && index >= half && (index - half) % stride == 0 {
                let j = (index - half) / stride
                gain = curve[j]
                step = j+1 < curve.count ? (curve[j+1] - gain) / Double(stride) : .zero
            }
            let m = mid.process(sum, eq, ms, gain, useTone, active)
            let s = stereo ? side.process(difference, eq, ss, gain, useTone, active) : 0
            let g = compressor.gain(m*m + s*s)
            let a = Float((m+s)*g), b = Float((m-s)*g)
            guard a.isFinite, b.isFinite else { throw AudioError.unsupported }
            data[0][i] = a
            if stereo { data[1][i] = b }
            gain += step
            index += 1
        }
        try output.write(from: buf)
        progress(base + (1 - base) * Double(index) / Double(file.length))
    }
    return applied
}
