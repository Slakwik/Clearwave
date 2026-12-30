import Accelerate
import AVFoundation

struct VoiceEcho {
    let delay: Int      // samples at 48 kHz
    let gain: Float     // signed reflection amplitude
}

// A delayed copy of speech adds a comb to its spectrum. In the real cepstrum
// the comb turns into a peak at the delay. Look for the same signed peak in
// several parts of the recording so pitch and isolated repeats don't qualify.
func findVoiceEcho(_ url: URL) throws -> VoiceEcho? {
    try Task.checkCancellation()
    let file = try AVAudioFile(forReading: url)
    let format = file.processingFormat
    let n = 65536, first = 2640, last = 16800 // 55–350 ms
    guard format.sampleRate == 48000, format.channelCount == 1,
          file.length >= 2 * n,
          let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(n)),
          let samples = buffer.floatChannelData?[0],
          let setup = vDSP_create_fftsetupD(16, FFTRadix(kFFTRadix2)) else { return nil }
    defer { vDSP_destroy_fftsetupD(setup) }
    var window = [Double](repeating: 0, count: n)
    vDSP_hann_windowD(&window, vDSP_Length(n), Int32(vDSP_HANN_DENORM))
    let chunks = min(18, max(3, Int(file.length) / n))
    let lo = n * 240 / 48000, hi = n * 8900 / 48000
    var votes = [[Float]]()
    var real = [Double](repeating: 0, count: n)
    var imag = real
    for part in 0..<chunks {
        try Task.checkCancellation()
        file.framePosition = (file.length - Int64(n)) * Int64(part) / Int64(chunks - 1)
        try file.read(into: buffer, frameCount: AVAudioFrameCount(n))
        let valid = Int(buffer.frameLength)
        guard valid >= n / 2 else { continue }
        real.withUnsafeMutableBufferPointer { r in
            imag.withUnsafeMutableBufferPointer { i in
                var spectrum = DSPDoubleSplitComplex(realp: r.baseAddress!, imagp: i.baseAddress!)
                var energy = 0.0
                for j in 0..<n {
                    r[j] = j < valid ? Double(samples[j]) * window[j] : 0
                    i[j] = 0
                    energy += r[j] * r[j]
                }
                guard energy > 0.0001, energy.isFinite else { return }
                vDSP_fft_zipD(setup, &spectrum, 1, 16, FFTDirection(FFT_FORWARD))
                var peak = 0.0
                for j in 0...n/2 {
                    r[j] = r[j] * r[j] + i[j] * i[j]
                    peak = max(peak, r[j])
                }
                // Mirror log power across Nyquist. Exclude rumble and hiss.
                var occupied = 0
                for j in 0...n/2 {
                    if j >= lo && j < hi {
                        if r[j] > peak * 1e-5 { occupied += 1 }
                        r[j] = log(r[j] + peak * 1e-8)
                    } else { r[j] = 0 }
                    i[j] = 0
                    if j > 0 { r[n-j] = r[j]; i[n-j] = 0 }
                }
                guard occupied > (hi - lo) / 30 else { return }
                vDSP_fft_zipD(setup, &spectrum, 1, 16, FFTDirection(FFT_INVERSE))
                let scale = 0.5 / Double(hi - lo)
                votes.append((first...last).map { Float(r[$0] * scale) })
            }
        }
    }
    guard votes.count >= 3 else { return nil }
    var column = [Float](repeating: 0, count: votes.count)
    var winner: VoiceEcho?
    var best: Float = 0.055
    for lag in first...last {
        if lag % 1024 == 0 { try Task.checkCancellation() }
        for j in votes.indices { column[j] = votes[j][lag - first] }
        column.sort()
        let median = (column[(column.count-1)/2] + column[column.count/2]) * 0.5
        guard abs(median) > best else { continue }
        let sign: Float = median > 0 ? 1 : -1
        let support = column.filter { $0 * sign > 0.035 }.count
        guard support * 3 >= 2 * column.count else { continue }
        best = abs(median)
        // Partially compensate for window taper. Cap feedback even if an
        // unusually strong periodic sound passes the consensus test.
        let fraction = Float(lag) / Float(n)
        winner = VoiceEcho(delay: lag, gain: sign * min(0.42, best * (1 + 6 * fraction * fraction)))
    }
    return winner
}

// Inverse comb filter with a short symmetric smoother centred on the detected
// lag. No lookahead or change in file length. Instantiate afresh after seeking.
struct VoiceEchoFilter {
    private var memory: [Float]
    private let gain: Float
    private var head = 0
    private var amount: Float?

    init(_ echo: VoiceEcho?) {
        if let echo, (2640...16800).contains(echo.delay) {
            memory = [Float](repeating: 0, count: echo.delay + 1)
            gain = min(0.42, max(-0.42, echo.gain))
        } else {
            memory = []
            gain = 0
        }
    }

    mutating func process(_ sample: Float, _ strength: Double) -> Float {
        guard gain != 0 else { return sample }
        let target = Float(max(0, min(1, strength)))
        let old = amount ?? target
        let mix = old + (target - old) / 480
        amount = mix
        let center = head + 1 == memory.count ? 0 : head + 1
        let next = center + 1 == memory.count ? 0 : center + 1
        let copy = 0.6 * memory[center] + 0.2 * (memory[head] + memory[next])
        let out = sample - gain * mix * copy
        memory[head] = out
        head = center
        return out
    }
}
