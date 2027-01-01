#include "TransientStage.h"
#include "SimdMath.h"
#include <algorithm>
#include <cmath>

namespace clarity
{

static constexpr double kPi = 3.14159265358979323846;

void TransientStage::prepare (double sampleRate, int /*maxChannels*/)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    const double scale = sr / 48000.0;

    // linear-phase low pass at 2.5 kHz (Blackman window, ~74 dB stop band): the complementary high band
    // leaks < -70 dB below ~1.5 kHz, so lowering it never touches the low/mid content.
    firLen = (int) std::lround (127.0 * scale) | 1;
    firDelay = (firLen - 1) / 2;
    fir.assign ((size_t) firLen, 0.0f);
    {
        const double fc = 2500.0 / sr;
        double sum = 0.0;
        std::vector<double> h ((size_t) firLen);
        for (int i = 0; i < firLen; ++i)
        {
            const double m = i - firDelay;
            const double sinc = m == 0 ? 2.0 * fc : std::sin (2.0 * kPi * fc * m) / (kPi * m);
            const double w = 0.42 - 0.5 * std::cos (2.0 * kPi * i / (firLen - 1)) + 0.08 * std::cos (4.0 * kPi * i / (firLen - 1));
            h[(size_t) i] = sinc * w;
            sum += h[(size_t) i];
        }
        for (int i = 0; i < firLen; ++i) fir[(size_t) i] = (float) (h[(size_t) i] / sum);
    }

    ramp   = std::max (4, (int) std::lround (0.0005 * sr));   // 0.5 ms
    maxRun = std::max (8, (int) std::lround (0.003 * sr));    // a click is at most 3 ms above threshold
    confirmWait = std::max (ramp + 1, (int) std::lround (0.0025 * sr));   // 2.5 ms to see a broadband onset
    look   = maxRun + confirmWait + 2 * ramp + 4;             // the decision is made before the audio leaves
    latency = firDelay + look;

    for (auto& c : dc)
    {
        c.firHist.assign ((size_t) firLen * 2, 0.0f); c.firPos = 0;
        c.xDelay.prepare (firDelay);
        c.xOut.prepare (look);
        c.hpOut.prepare (look);
        c.gain.assign ((size_t) look, 1.0f); c.gainPos = 0;
        c.lowHist.prepare (std::max (1, (int) std::lround (0.003 * sr)));
    }

    auto coef = [this] (double ms) { return (float) std::exp (-1.0 / (0.001 * ms * sr)); };
    decayFast = coef (0.3);
    decayLowPeak = coef (50.0);
    refCoef = 1.0f - coef (20.0);
    reset();
}

void TransientStage::reset()
{
    for (auto& c : dc)
    {
        std::fill (c.firHist.begin(), c.firHist.end(), 0.0f); c.firPos = 0;
        std::fill (c.xDelay.d.begin(), c.xDelay.d.end(), 0.0f);
        std::fill (c.xOut.d.begin(), c.xOut.d.end(), 0.0f);
        std::fill (c.hpOut.d.begin(), c.hpOut.d.end(), 0.0f);
        std::fill (c.gain.begin(), c.gain.end(), 1.0f);
        c.fastEnv = 0.0f; c.refMs = 0.0f; c.inRun = false; c.runLen = 0; c.runPeak = 0.0f; c.longRun = false;
        c.refRun = 0.0f; c.warm = 0; c.pendWait = 0; c.pendAgo = 0;
        c.lowMs = c.lowRun = 0.0f;
        std::fill (c.lowHist.d.begin(), c.lowHist.d.end(), 0.0f);
    }
}

float TransientStage::firLow (DeclickChannel& c, float x) noexcept
{
    c.firPos = (c.firPos == 0 ? firLen : c.firPos) - 1;
    c.firHist[(size_t) c.firPos] = x;
    c.firHist[(size_t) c.firPos + (size_t) firLen] = x;
    return simd::dot (fir.data(), c.firHist.data() + c.firPos, firLen);   // history[k] = x[n - k]
}

void TransientStage::writeClickGain (DeclickChannel& s, int pos, int endAgo, int len, float g) const noexcept
{
    // gain slots are written ahead of the output: slot (pos - j) holds the sample j samples back
    const int L = look;
    auto slot = [&] (int j) -> float& { return s.gain[(size_t) (((pos - j) % L + L) % L)]; };
    auto rampGain = [&] (int k) { const float t = (float) k / (float) (ramp + 1);
                                  return g + (1.0f - g) * 0.5f * (1.0f - std::cos ((float) kPi * t)); };
    for (int j = endAgo; j < endAgo + len; ++j)            slot (j) = std::min (slot (j), g);
    for (int k = 1; k <= ramp; ++k) slot (endAgo + len - 1 + k) = std::min (slot (endAgo + len - 1 + k), rampGain (k));   // fade in
    for (int k = 1; k <= ramp && endAgo - k >= 0; ++k) slot (endAgo - k) = std::min (slot (endAgo - k), rampGain (k));   // fade out
}

void TransientStage::declick (float* const* ch, int nch, int n, const TransientParams& p, bool active) noexcept
{
    const bool on = active && p.declickOn && p.declickAmount > 0.0f;
    const float k = 12.0f - 8.0f * std::clamp (p.declickSens, 0.0f, 1.0f);   // threshold: k x level before the event
    const float amount = std::clamp (p.declickAmount, 0.0f, 1.0f);
    const int L = look;

    for (int c = 0; c < std::min (nch, 2); ++c)
    {
        auto& s = dc[(size_t) c];
        float* d = ch[c];
        for (int i = 0; i < n; ++i)
        {
            const float x = d[i];
            const float lp = firLow (s, x);
            const float xd = s.xDelay.push (x);   // aligned with lp
            const float hp = xd - lp;

            // gain slot of the current sample: read what was written L samples ago, reset it for the new one
            const int pos = s.gainPos;
            const float gOut = s.gain[(size_t) pos];
            s.gain[(size_t) pos] = 1.0f;

            if (on)
                detect (s, pos, hp, lp, k, amount);
            else
            {
                s.inRun = false; s.runLen = 0; s.fastEnv = 0.0f; s.pendWait = 0;
                s.refMs += refCoef * (hp * hp - s.refMs);
            }

            s.gainPos = pos + 1 >= L ? 0 : pos + 1;
            const float xo = s.xOut.push (xd);
            const float ho = s.hpOut.push (hp);
            d[i] = gOut >= 1.0f ? xo : xo - (1.0f - gOut) * ho;   // gain 1: the delayed input, bit-exact
        }
    }
}

void TransientStage::detect (DeclickChannel& s, int pos, float hp, float lp, float k, float amount) noexcept
{
    const float a = std::abs (hp);
    s.fastEnv = std::max (a, s.fastEnv * decayFast);
    // level before the event: slow RMS of the high band, frozen while a run lasts
    if (! s.inRun) s.refRun = s.refMs;
    s.refMs += refCoef * (hp * hp - s.refMs);
    // low band peak (instant attack, 50 ms release), also remembered 3 ms back (before the FIR's pre-ringing)
    s.lowMs = std::max (std::abs (lp), s.lowMs * decayLowPeak);
    const float lowBefore = s.lowHist.push (s.lowMs);
    if (s.warm < look) ++s.warm;
    const float thr = k * std::sqrt (s.refRun) + 1e-5f;

    // a finished run waits confirmWait samples: if the low band rises meanwhile, it was a broadband transient
    if (s.pendWait > 0)
    {
        ++s.pendAgo;
        if (s.lowMs > 1.5f * s.pendLowRef + 1e-4f) s.pendWait = 0;   // cancelled
        else if (--s.pendWait == 0)
        {
            writeClickGain (s, pos, s.pendAgo, s.pendLen, s.pendGain);
            clickCount.fetch_add (1, std::memory_order_relaxed);
        }
    }

    if (! s.inRun)
    {
        if (s.fastEnv > thr && s.warm >= look)
        {
            s.inRun = true; s.runLen = 1; s.runPeak = a; s.longRun = false;
            s.lowRun = lowBefore;
            if (s.pendWait > 0)   // a burst right after another: one event from the first one's start
            {
                s.runLen = s.pendAgo + s.pendLen;
                s.runPeak = std::max (a, s.pendPeak);
                s.lowRun = s.pendLowRef;
                s.pendWait = 0;
            }
        }
        return;
    }
    ++s.runLen;
    s.runPeak = std::max (s.runPeak, a);
    if (s.runLen > maxRun) { s.longRun = true; s.refRun = s.refMs; }   // not a click: follow the new level
    if (s.fastEnv > thr) return;

    // back to the level before the event: a short burst is a click candidate
    const bool broadband = s.lowMs > 1.5f * s.lowRun + 1e-4f;
    if (! s.longRun && ! broadband && s.runPeak > thr && s.pendWait == 0)
    {
        const float full = std::clamp (thr / s.runPeak, 0.03f, 1.0f);   // pull the burst down towards the threshold
        s.pendGain = std::pow (full, amount);
        s.pendLen = s.runLen;
        s.pendAgo = 0;
        s.pendLowRef = s.lowRun;
        s.pendPeak = s.runPeak;
        s.pendWait = confirmWait;
    }
    s.inRun = false; s.runLen = 0; s.longRun = false;
}

void TransientStage::process (float* const* ch, int nch, int n, const TransientParams& p, bool active) noexcept
{
    declick (ch, nch, n, p, active);
}

} // namespace clarity
