#include "TruePeakGuard.h"
#include "SimdMath.h"
#include <algorithm>
#include <cmath>

namespace clarity
{

static double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) { term *= (x / (2.0 * k)) * (x / (2.0 * k)); sum += term; }
    return sum;
}

void TruePeakGuard::prepare (double sampleRate, int numChannels)
{
    sr = sampleRate;
    nc = std::clamp (numChannels, 1, 2);
    // interpolator: 64-tap Kaiser-windowed sinc at 4x, every phase normalised to unity DC gain (as LoudnessMeter)
    constexpr double pi = 3.14159265358979323846;
    constexpr int N = phases * taps;
    const double beta = 8.0, centre = 0.5 * (N - 1), i0b = besselI0 (beta);
    std::array<double, N> h {};
    for (int i = 0; i < N; ++i)
    {
        const double x = (i - centre) / (double) phases;
        const double sinc = std::abs (x) < 1e-12 ? 1.0 : std::sin (pi * x) / (pi * x);
        const double r = (i - centre) / centre;
        h[(size_t) i] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0b;
    }
    for (int p = 0; p < phases; ++p)
    {
        double s = 0.0;
        for (int k = 0; k < taps; ++k) s += h[(size_t) (k * phases + p)];
        for (int k = 0; k < taps; ++k) coef[(size_t) p][(size_t) k] = (float) (h[(size_t) (k * phases + p)] / s);
    }
    // look-ahead 1 ms: long enough for a smooth gain ramp, short for LIVE
    W = std::max (8, (int) std::lround (0.001 * sr));
    detDelay = taps / 2;                       // the interpolated values describe the signal ~taps/2 samples ago
    latency = detDelay + W - 1;
    rel = (float) std::exp (-1.0 / (0.05 * sr));   // 50 ms release
    dqVal.assign ((size_t) W + 2, 1.0f); dqIdx.assign ((size_t) W + 2, 0);
    mHist.assign ((size_t) W, 1.0f);
    for (auto& s : sig) s.assign ((size_t) latency + 1, 0.0f);
    reset();
}

void TruePeakGuard::reset() noexcept
{
    for (auto& hh : hist) hh.fill (0.0f);
    hpos = { 0, 0 };
    dqHead = dqTail = 0; boxSum = (double) W; std::fill (mHist.begin(), mHist.end(), 1.0f); mPos = 0;
    t = 0; g = 1.0f; sPos = 0; shownGainDb = 0.0f;
    for (auto& s : sig) std::fill (s.begin(), s.end(), 0.0f);
}

float TruePeakGuard::truePeak (int c, float x) noexcept
{
    auto& hh = hist[(size_t) c];
    int& pos = hpos[(size_t) c];
    pos = (pos == 0 ? taps : pos) - 1;
    hh[(size_t) pos] = x; hh[(size_t) pos + taps] = x;     // mirrored ring: xs[k] = x[n - k]
    const float* xs = hh.data() + pos;
    float peak = std::abs (xs[detDelay]);                    // the sample itself (aligned with the interpolation)
    for (int p = 0; p < phases; ++p)
        peak = std::max (peak, std::abs (simd::dot (coef[(size_t) p].data(), xs, taps)));
    return peak;
}

void TruePeakGuard::process (float* const* ch, int nch, int n, bool active, float ceilingDb) noexcept
{
    nch = std::min (nch, nc);
    const float c = std::pow (10.0f, ceilingDb / 20.0f);
    const float cDet = c * 0.995f;                          // small margin for the interpolator error
    const int Q = (int) dqVal.size(), L = (int) sig[0].size();
    float minGain = 1.0f;
    for (int i = 0; i < n; ++i)
    {
        float gain = 1.0f;
        float tp = 0.0f;
        for (int cc = 0; cc < nch; ++cc) tp = std::max (tp, truePeak (cc, ch[cc][i]));
        if (active && ! testHardClamp)
        {
            const float gt = tp > cDet ? cDet / tp : 1.0f;
            // sliding minimum over the last W required gains
            while (dqTail != dqHead && dqVal[(size_t) ((dqTail - 1 + Q) % Q)] >= gt) dqTail = (dqTail - 1 + Q) % Q;
            dqVal[(size_t) dqTail] = gt; dqIdx[(size_t) dqTail] = t; dqTail = (dqTail + 1) % Q;
            while (t - dqIdx[(size_t) dqHead] >= W) dqHead = (dqHead + 1) % Q;
            const float m = dqVal[(size_t) dqHead];
            // box average over W -> reaches the minimum exactly when the peak leaves the delay
            boxSum += (double) m - (double) mHist[(size_t) mPos];
            mHist[(size_t) mPos] = m; if (++mPos >= W) mPos = 0;
            const float s = (float) (boxSum / (double) W);
            g = s < g ? s : s + rel * (g - s);
            gain = std::min (g, s);
        }
        else
        {
            // keep the detector history warm, gain path neutral
            dqHead = dqTail = 0; boxSum = (double) W; std::fill (mHist.begin(), mHist.end(), 1.0f); g = 1.0f;
        }
        ++t;
        minGain = std::min (minGain, gain);
        for (int cc = 0; cc < nch; ++cc)
        {
            auto& d = sig[(size_t) cc];
            const float delayed = d[(size_t) ((sPos - latency + L) % L)];
            d[(size_t) sPos] = ch[cc][i];
            float y = delayed * gain;
            if (active) y = std::clamp (y, -c, c);           // estimation error only - normally inactive
            ch[cc][i] = y;
        }
        if (++sPos >= L) sPos = 0;
    }
    shownGainDb = 20.0f * std::log10 (std::max (minGain, 1e-6f));
}

} // namespace clarity
