import Foundation

// Per-stream speech finishing stage. Both rendering paths supply 48 kHz mono.
// State is value-only, with no lookahead, allocations or locks on the audio thread.
struct VoiceTone {
    private struct Band {
        let b, a1, a2: Double
        var z1 = 0.0, z2 = 0.0
        init(_ frequency: Double, _ q: Double) {
            let w = 2 * Double.pi * frequency / 48_000
            let alpha = sin(w) / (2 * q)
            b = alpha / (1 + alpha)
            a1 = -2 * cos(w) / (1 + alpha)
            a2 = (1 - alpha) / (1 + alpha)
        }
        mutating func process(_ x: Double) -> Double {
            let y = b * x + z1
            z1 = z2 - a1 * y
            z2 = -b * x - a2 * y
            return y
        }
    }

    private var lowMid = Band(340, 0.85), presence = Band(2800, 0.95)
    private var hiss = Band(6800, 1.3), body = Band(710, 0.42)
    private var hp1 = 0.0, hp2 = 0.0
    private var rumble = 0.0, clarity = 0.0, deEss = 0.0, level = 0.0
    private var started = false
    private var fullPower = 0.0, hissPower = 0.0, essCut = 0.0
    private var blockPower = 0.0, bodyPower = 0.0, longPower = 0.0
    private var samples = 0, hold = 0
    private var target = 1.0, gain = 1.0, peakGain = 1.0

    // Once per 5 ms, estimate the phrase level. Only raise gain with sufficient
    // midrange speech energy. Hold the last setting through short gaps and tails.
    private mutating func updateGain() {
        let power = blockPower / 240
        let speech = bodyPower / 240
        blockPower = 0
        bodyPower = 0
        samples = 0
        longPower += (power - longPower) * (power > longPower ? 0.10 : 0.025)
        if speech > 0.000025 || power > 0.015 {
            let correction = pow(0.012 / (longPower + 1e-10), 0.30)
            let confidence = min(1, max(0, (speech - 0.000025) / 0.00012))
            let boost = 1 + 1.51 * confidence
            // A falling level at the end of a word must not bring up the room.
            if power > longPower * 0.18 || correction < target {
                target = min(boost, max(0.30, correction))
            }
            hold = 44
        } else if hold > 0 {
            hold -= 1
        } else {
            target = 1
        }
    }

    mutating func process(_ sample: Float, _ settings: VoiceSettings) -> Float {
        let x = sample.isFinite ? Double(sample) : 0
        // Smooth automation over ~10 ms. Prime immediately on the first frame.
        let k = started ? 1.0 / 480.0 : 1.0
        started = true
        rumble += (settings.rumble - rumble) * k
        clarity += (settings.clarity - clarity) * k
        deEss += (settings.deEss - deEss) * k
        level += (settings.level - level) * k

        // Two-integrator state-variable high-pass. At 112 Hz and below,
        // tan(pi*f/fs) differs from pi*f/fs by less than 0.002 percent.
        let g = (Double.pi / 48_000) * (22 + 90 * rumble)
        let h = (x - (1.41421356 + g) * hp1 - hp2) / (1 + g * (1.41421356 + g))
        let band = hp1 + g * h
        hp1 = band + g * h
        hp2 += 2 * g * band
        var y = x + min(1, 10 * rumble) * (h - x)
        y -= clarity * 0.25 * lowMid.process(y)
        y += clarity * 0.35 * presence.process(y)

        // Reduce only the sibilant band, with a relative detector and a floor.
        let s = hiss.process(y)
        fullPower += (y * y - fullPower) / 144
        hissPower += (s * s - hissPower) / 144
        let ratio = hissPower / (fullPower + 0.000002)
        let demand = min(0.68, max(0, (ratio - 0.22) * 1.38))
        essCut += (demand - essCut) * (demand > essCut ? 1.0/96 : 1.0/2880)
        y -= deEss * essCut * s

        let mid = body.process(y)
        bodyPower += mid * mid
        blockPower += y * y
        samples += 1
        if samples == 240 { updateGain() }
        gain += (target - gain) * (target < gain ? 1.0/1920 : 1.0/12000)
        y *= 1 + level * (gain - 1)

        // Instant sample-peak protection, 90 ms recovery. Keep bypass transparent.
        let ceiling = 1.0 - 0.11 * min(1, 10 * (rumble + clarity + deEss + level))
        peakGain += (1 - peakGain) / 4320
        if abs(y) * peakGain > ceiling { peakGain = ceiling / abs(y) }
        return Float(y * peakGain)
    }
}
