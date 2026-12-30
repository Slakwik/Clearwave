import Accelerate
import AVFoundation

// Single-channel weighted prediction error. Each frequency learns how much
// of earlier speech returns as a late reflection. A four-hop gap keeps the
// direct signal and early reflections out of the prediction history.
private struct RoomPredictor {
    typealias Complex = SIMD2<Float>
    static let taps = 16, delay = 4
    let frames: Int
    private var wr, wi, weight, energy: [Float]
    private var matrix: [Complex], coeff: [Complex]

    init(frames: Int) {
        self.frames = frames
        wr = .init(repeating: 0, count: frames)
        wi = wr; weight = wr; energy = wr
        matrix = .init(repeating: .zero, count: Self.taps * Self.taps)
        coeff = .init(repeating: .zero, count: Self.taps)
    }

    private func product(_ a: Complex, _ b: Complex) -> Complex {
        Complex(a.x*b.x - a.y*b.y, a.x*b.y + a.y*b.x)
    }
    private func conjugate(_ a: Complex) -> Complex {Complex(a.x, -a.y)}
    private func power(_ a: Complex) -> Float {a.x*a.x + a.y*a.y}

    // Solve the Hermitian normal equations in place. Diagonal loading
    // limits overfitting in quiet sections and sustained vowels.
    private mutating func solve() -> Bool {
        let n = Self.taps
        var trace: Float = 0
        for i in 0..<n {trace += matrix[i*n+i].x}
        guard trace.isFinite, trace > 0 else {return false}
        let loading = 0.008 * trace / Float(n)
        for i in 0..<n {
            let d = matrix[i*n+i].x + loading
            guard d > 0 else {return false}
            coeff[i] /= d
            for k in (i+1)..<n {matrix[i*n+k] /= d}
            for j in (i+1)..<n {
                let v = conjugate(matrix[i*n+j]) * d
                coeff[j] -= product(v, coeff[i])
                for k in j..<n {matrix[j*n+k] -= product(v, matrix[i*n+k])}
            }
        }
        for i in (0..<n).reversed() {
            for j in (i+1)..<n {coeff[i] -= product(matrix[i*n+j], coeff[j])}
        }
        return true
    }

    mutating func apply(_ r: UnsafeMutablePointer<Float>, _ i: UnsafeMutablePointer<Float>, strength: Float) {
        let taps = Self.taps, delay = Self.delay, start = taps + delay - 1
        let count = frames - start
        guard count >= taps * 5 else {return}
        var total: Float = 0
        for t in 0..<frames {
            energy[t] = r[t]*r[t] + i[t]*i[t]
            total += energy[t]
        }
        guard total > Float(frames)*1e-10, total.isFinite else {return}
        let floor = total * 0.003 / Float(frames)
        let length = vDSP_Length(count)
        for pass in 0..<2 {
            for t in start..<frames {
                let p = (energy[t-1] + 2*energy[t] + energy[min(t+1,frames-1)]) * 0.25
                weight[t-start] = 1 / (floor + p)
            }
            // Form XᴴWX and XᴴWy from delayed slices of this frequency bin.
            wr.withUnsafeMutableBufferPointer { a in
                wi.withUnsafeMutableBufferPointer { b in
                    var weighted = DSPSplitComplex(realp: a.baseAddress!, imagp: b.baseAddress!)
                    var result = DSPSplitComplex(realp: a.baseAddress! + count, imagp: b.baseAddress! + count)
                    for j in 0..<taps {
                        let shift = start-delay-j
                        vDSP_vmul(r+shift,1,weight,1,weighted.realp,1,length)
                        vDSP_vmul(i+shift,1,weight,1,weighted.imagp,1,length)
                        for k in j...taps {
                            let s = k == taps ? start : start-delay-k
                            var x = DSPSplitComplex(realp: r+s, imagp: i+s)
                            vDSP_zidotpr(&weighted,1,&x,1,&result,length)
                            let z = Complex(result.realp.pointee, result.imagp.pointee)
                            if k == taps {coeff[j] = z} else {matrix[j*taps+k] = z}
                        }
                    }
                }
            }
            guard solve() else {return}
            // Reverse traversal keeps the original prediction history intact.
            for t in (start..<frames).reversed() {
                var echo = Complex.zero
                for j in 0..<taps {
                    let s = t-delay-j
                    echo += product(coeff[j], Complex(r[s],i[s]))
                }
                let x = Complex(r[t], i[t])
                if pass == 0 {energy[t] = power(x-echo); continue}
                // Bound correction so a model mismatch cannot create a
                // new tail in silence or amplify an isolated consonant.
                let dry = power(x), correction = power(echo)
                if correction > 0.90 * dry {echo *= sqrt(0.90 * dry / correction)}
                let wet = x - echo * strength
                let wetPower = power(wet)
                if wetPower.isFinite {
                    let g: Float = wetPower > 1.18*dry ? sqrt(1.18*dry/wetPower) : 1
                    r[t] = wet.x*g; i[t] = wet.y*g
                }
            }
        }
    }
}

private enum RoomSTFT {
    static let hop = 512, size = 2048, bins = 641
    static let window = (0..<size).map {Float(sin(.pi * Double($0) / Double(size)))}

    static func transform(_ x: UnsafeMutablePointer<Float>, _ n: Int, plan: FFTSetup) throws {
        let frames = (n+hop-1)/hop + 3
        var re = [Float](repeating: 0, count: frames*(size/2+1)), im = re
        var real = [Float](repeating: 0, count: size), imag = real
        func fft(_ direction: Int) {
            real.withUnsafeMutableBufferPointer { a in
                imag.withUnsafeMutableBufferPointer { b in
                    var z = DSPSplitComplex(realp: a.baseAddress!, imagp: b.baseAddress!)
                    vDSP_fft_zip(plan,&z,1,11,FFTDirection(direction))
                }
            }
        }
        for t in 0..<frames {
            let base = (t-3)*hop
            for j in 0..<size {
                real[j] = base+j >= 0 && base+j < n ? x[base+j]*window[j] : 0
                imag[j] = 0
            }
            fft(FFT_FORWARD)
            for k in 0...size/2 {re[k*frames+t] = real[k]; im[k*frames+t] = imag[k]}
        }
        var filter = RoomPredictor(frames: frames)
        try re.withUnsafeMutableBufferPointer { a in
            try im.withUnsafeMutableBufferPointer { b in
                for k in 2..<bins {
                    if k % 32 == 0 {try Task.checkCancellation()}
                    let depth = min(1,Float(k-1)/3,Float(bins-k)/96)
                    filter.apply(a.baseAddress! + k*frames, b.baseAddress! + k*frames, strength: depth)
                }
            }
        }
        vDSP_vclr(x, 1, vDSP_Length(n))
        for t in 0..<frames {
            let base = (t-3)*hop
            for k in 0...size/2 {real[k] = re[k*frames+t]; imag[k] = im[k*frames+t]}
            for k in 1..<size/2 {real[size-k] = real[k]; imag[size-k] = -imag[k]}
            fft(FFT_INVERSE)
            // Squared sine with 75% overlap sums to two.
            for j in max(0,-base)..<min(size,n-base) {
                x[base+j] += real[j]*window[j]/Float(2*size)
            }
        }
    }
}

// Bounded working set independent of recording length. Adjacent estimates
// crossfade in sample alignment, so the result can be mixed with dry audio.
func voiceRoom(_ input:URL, _ output:URL, _ progress:(Double)->Void) throws {
    let source = try AVAudioFile(forReading: input)
    let fmt = source.processingFormat
    let block = 1024*RoomSTFT.hop, overlap = 72*RoomSTFT.hop
    let length = Int(source.length)
    guard length > 0, fmt.channelCount == 1, fmt.sampleRate == 48000,
          let buffer = AVAudioPCMBuffer(pcmFormat:fmt, frameCapacity: 16384),
          let channel = buffer.floatChannelData?[0],
          let plan = vDSP_create_fftsetup(11, FFTRadix(kFFTRadix2)) else {throw AudioError.unsupported}
    defer {vDSP_destroy_fftsetup(plan)}
    let writer = try AVAudioFile(forWriting:output, settings:fmt.settings.merging([AVLinearPCMIsNonInterleaved:false]){_,new in new})
    var samples = [Float](repeating:0, count:block)
    var tail = [Float](repeating:0, count:overlap)
    var position = 0
    progress(0)
    while position < length {
        try Task.checkCancellation()
        // Give a short final section sufficient preceding speech to fit.
        let start = min(position, max(0, length-block/2))
        source.framePosition = Int64(start)
        let count = min(block, length-start)
        try samples.withUnsafeMutableBufferPointer { blockData in
            var loaded = 0
            while loaded < count {
                try source.read(into:buffer,frameCount:AVAudioFrameCount(min(16384,count-loaded)))
                let got = Int(buffer.frameLength)
                guard got > 0 else {throw AudioError.unsupported}
                (blockData.baseAddress! + loaded).update(from:channel,count:got)
                loaded += got
            }
            try RoomSTFT.transform(blockData.baseAddress!, count, plan:plan)
        }
        let skip = position-start
        let ready = count-skip-(start+count == length ? 0 : overlap)
        if position > 0 {
            for j in 0..<overlap {
                let blend = Float(max(0,j-24*RoomSTFT.hop))/Float(overlap-24*RoomSTFT.hop)
                samples[skip+j] = tail[j] + blend*(samples[skip+j]-tail[j])
            }
        }
        if start+count < length {
            for j in 0..<overlap {tail[j] = samples[skip+ready+j]}
        }
        try samples.withUnsafeBufferPointer { blockData in
            for offset in stride(from:0,to:ready,by:16384) {
                let chunk = min(16384,ready-offset)
                buffer.frameLength = AVAudioFrameCount(chunk)
                channel.update(from:blockData.baseAddress! + skip + offset,count:chunk)
                try writer.write(from:buffer)
            }
        }
        position += ready
        progress(Double(position)/Double(length))
    }
}
