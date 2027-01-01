#include "Loudness.h"
#include "SimdMath.h"
#include <algorithm>
#include <cmath>

namespace clarity
{

static double besselI0 (double x)
{
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 50; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

void LoudnessMeter::prepare (double sampleRate, int numChannels, bool shortTermOnly)
{
    stOnly = shortTermOnly;
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    nch = std::clamp (numChannels, 1, 2);
    hopLen = std::max (1, (int) std::lround (sr * 0.1));

    // K-weighting (BS.1770-4), coefficients derived for any sample rate (same analog prototype as
    // the 48 kHz table in the standard): stage 1 high shelf, stage 2 RLB high pass.
    const double pi = 3.14159265358979323846;
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (pi * f0 / sr), Vh = std::pow (10.0, G / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        Biquad s;
        s.b0 = (Vh + Vb * K / Q + K * K) / a0;
        s.b1 = 2.0 * (K * K - Vh) / a0;
        s.b2 = (Vh - Vb * K / Q + K * K) / a0;
        s.a1 = 2.0 * (K * K - 1.0) / a0;
        s.a2 = (1.0 - K / Q + K * K) / a0;
        for (auto& c : kw) c[0] = s;
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (pi * f0 / sr), a0 = 1.0 + K / Q + K * K;
        Biquad s;
        s.b0 = 1.0; s.b1 = -2.0; s.b2 = 1.0;
        s.a1 = 2.0 * (K * K - 1.0) / a0;
        s.a2 = (1.0 - K / Q + K * K) / a0;
        for (auto& c : kw) c[1] = s;
    }

    // true-peak interpolator: 64-tap Kaiser-windowed sinc, cut-off at the original Nyquist
    constexpr int N = tpPhases * tpTaps;
    const double beta = 8.0, centre = 0.5 * (N - 1), i0b = besselI0 (beta);
    std::array<double, N> h {};
    for (int i = 0; i < N; ++i)
    {
        const double t = (i - centre) / (double) tpPhases;
        const double sinc = std::abs (t) < 1e-12 ? 1.0 : std::sin (pi * t) / (pi * t);
        const double r = (i - centre) / centre;
        h[(size_t) i] = sinc * besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0b;
    }
    // normalise every phase to unity DC gain (no level error on low frequencies)
    for (int p = 0; p < tpPhases; ++p)
    {
        double s = 0.0;
        for (int k = 0; k < tpTaps; ++k) s += h[(size_t) (k * tpPhases + p)];
        for (int k = 0; k < tpTaps; ++k) tpCoef[(size_t) p][(size_t) k] = (float) (h[(size_t) (k * tpPhases + p)] / s);
    }
    clear();
}

void LoudnessMeter::clear() noexcept
{
    for (auto& c : kw) for (auto& s : c) { s.z1 = 0.0; s.z2 = 0.0; }
    hopSum = 0.0; hopPos = 0; hopCount = 0; hops.fill (0.0);
    std::fill (histEnergy.begin(), histEnergy.end(), 0.0);
    std::fill (histCount.begin(), histCount.end(), 0);
    for (auto& hh : tpHist) hh.fill (0.0f);
    tpPos = { 0, 0 }; tpMax = 0.0f;
    mLufs.store (silent); sLufs.store (silent); iLufs.store (silent); tpDb.store (silent);
}

float LoudnessMeter::truePeakSample (int ch, float x) noexcept
{
    auto& hist = tpHist[(size_t) ch];
    int& pos = tpPos[(size_t) ch];
    pos = (pos == 0 ? tpTaps : pos) - 1;
    hist[(size_t) pos] = x; hist[(size_t) pos + tpTaps] = x;   // mirrored: contiguous read of the last tpTaps samples
    const float* xs = hist.data() + pos;                          // xs[k] = x[n - k]
    float peak = std::abs (x);
    for (int p = 0; p < tpPhases; ++p)
    {
        peak = std::max (peak, std::abs (simd::dot (tpCoef[(size_t) p].data(), xs, tpTaps)));
    }
    return peak;
}

static double energyToLufs (double meanSquare) { return -0.691 + 10.0 * std::log10 (std::max (meanSquare, 1e-30)); }

void LoudnessMeter::endOfHop() noexcept
{
    for (size_t i = hops.size() - 1; i > 0; --i) hops[i] = hops[i - 1];
    hops[0] = hopSum / (double) hopLen;   // mean square of this hop (channel sum)
    hopSum = 0.0;
    ++hopCount;

    if (hopCount >= 4 && ! stOnly)
    {
        const double ms4 = (hops[0] + hops[1] + hops[2] + hops[3]) * 0.25;
        const double l = energyToLufs (ms4);
        mLufs.store ((float) l);
        // gating block (400 ms, 75 % overlap): absolute gate -70 LUFS
        if (l > histLo)
        {
            const int bin = std::min (histBins - 1, (int) ((l - histLo) / histStep));
            histEnergy[(size_t) bin] += ms4;
            ++histCount[(size_t) bin];
        }
        // integrated: relative gate 10 LU below the absolute-gated mean
        double e = 0.0; long long c = 0;
        for (int b = 0; b < histBins; ++b) { e += histEnergy[(size_t) b]; c += histCount[(size_t) b]; }
        if (c > 0)
        {
            const double relGate = energyToLufs (e / (double) c) - 10.0;
            const int first = std::clamp ((int) std::ceil ((relGate - histLo) / histStep), 0, histBins);
            double e2 = 0.0; long long c2 = 0;
            for (int b = first; b < histBins; ++b) { e2 += histEnergy[(size_t) b]; c2 += histCount[(size_t) b]; }
            if (c2 > 0) iLufs.store ((float) energyToLufs (e2 / (double) c2));
        }
    }
    if (hopCount >= 30)
    {
        double s = 0.0;
        for (double v : hops) s += v;
        sLufs.store ((float) energyToLufs (s / 30.0));
    }
}

void LoudnessMeter::process (const float* L, const float* R, int n) noexcept
{
    if (resetRequested.exchange (false)) clear();
    if (L == nullptr || n <= 0) return;
    const bool stereo = nch > 1 && R != nullptr;
    float blockPeak = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const double l = kw[0][1].run (kw[0][0].run ((double) L[i]));
        double sum = l * l;
        if (! stOnly) blockPeak = std::max (blockPeak, truePeakSample (0, L[i]));
        if (stereo)
        {
            const double r = kw[1][1].run (kw[1][0].run ((double) R[i]));
            sum += r * r;
            if (! stOnly) blockPeak = std::max (blockPeak, truePeakSample (1, R[i]));
        }
        hopSum += sum;
        if (++hopPos >= hopLen) { hopPos = 0; endOfHop(); }
    }
    if (blockPeak > tpMax)
    {
        tpMax = blockPeak;
        tpDb.store (20.0f * std::log10 (std::max (tpMax, 1e-10f)));
    }
}

} // namespace clarity
