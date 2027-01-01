#include "Analyzer.h"
#include <algorithm>
#include <cmath>

namespace clarity
{

void AnalyzerCapture::push (int source, const float* L, const float* R, int n) noexcept
{
    auto& rl = ring[(size_t) source][0];
    auto& rr = ring[(size_t) source][1];
    int pos = writePos[(size_t) source].load (std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
    {
        rl[(size_t) pos] = L[i];
        rr[(size_t) pos] = R != nullptr ? R[i] : L[i];
        pos = (pos + 1) & (ringSize - 1);
    }
    writePos[(size_t) source].store (pos, std::memory_order_release);
    total[(size_t) source].fetch_add (n, std::memory_order_acq_rel);
}

void AnalyzerCapture::readStereoAt (int source, long long start, float* L, float* R, int n) const noexcept
{
    const auto& rl = ring[(size_t) source][0];
    const auto& rr = ring[(size_t) source][1];
    for (int i = 0; i < n; ++i)
    {
        const auto idx = (size_t) ((start + i) & (long long) (ringSize - 1));
        L[i] = rl[idx]; R[i] = rr[idx];
    }
}

void AnalyzerCapture::read (int source, int mode, float* dest, int n) const noexcept
{
    const auto& rl = ring[(size_t) source][0];
    const auto& rr = ring[(size_t) source][1];
    const int pos = writePos[(size_t) source].load (std::memory_order_acquire);
    n = std::min (n, ringSize);
    for (int i = 0; i < n; ++i)
    {
        const int idx = (pos - n + i) & (ringSize - 1);
        const float l = rl[(size_t) idx], r = rr[(size_t) idx];
        switch (mode)
        {
            case 1:  dest[i] = 0.5f * (l - r); break;   // side
            case 2:  dest[i] = l; break;
            case 3:  dest[i] = r; break;
            default: dest[i] = 0.5f * (l + r); break;   // mid
        }
    }
}

SpectrumComputer::SpectrumComputer (int numPoints, float lo, float hi) : minHz (lo), maxHz (hi)
{
    pointHz.resize ((size_t) numPoints);
    for (int i = 0; i < numPoints; ++i)
        pointHz[(size_t) i] = minHz * std::pow (maxHz / minHz, (float) i / (float) (numPoints - 1));
    avg.assign ((size_t) numPoints, -200.0f);
    hold.assign ((size_t) numPoints, -200.0f);
}

void SpectrumComputer::configure (int newOrder)
{
    order = std::clamp (newOrder, 10, 15);
    n = 1 << order;
    fft = std::make_unique<juce::dsp::FFT> (order);
    window.resize ((size_t) n);
    windowSum = 0.0f;
    constexpr double a0 = 0.35875, a1 = 0.48829, a2 = 0.14128, a3 = 0.01168;   // 4-term Blackman-Harris
    for (int i = 0; i < n; ++i)
    {
        const double x = 2.0 * juce::MathConstants<double>::pi * (double) i / (double) n;
        window[(size_t) i] = (float) (a0 - a1 * std::cos (x) + a2 * std::cos (2 * x) - a3 * std::cos (3 * x));
        windowSum += window[(size_t) i];
    }
    buf.assign ((size_t) n * 2, 0.0f);
    power.assign ((size_t) n / 2 + 1, 0.0f);
    prefix.assign ((size_t) n / 2 + 2, 0.0f);
}

bool SpectrumComputer::update (const AnalyzerCapture& cap, int source, const SpectrumSettings& s, float dt)
{
    if (s.fftOrder != order || fft == nullptr) configure (s.fftOrder);

    cap.read (source, s.channelMode, buf.data(), n);
    for (int i = 0; i < n; ++i) buf[(size_t) i] *= window[(size_t) i];
    std::fill (buf.begin() + n, buf.end(), 0.0f);
    fft->performFrequencyOnlyForwardTransform (buf.data(), true);

    const int nb = n / 2 + 1;
    const float norm = 2.0f / windowSum;   // full-scale sine -> 0 dB
    prefix[0] = 0.0f;
    for (int k = 0; k < nb; ++k)
    {
        const float a = buf[(size_t) k] * norm;
        power[(size_t) k] = a * a;
        prefix[(size_t) k + 1] = prefix[(size_t) k] + power[(size_t) k];
    }

    const float binHz = (float) (cap.sampleRate / (double) n);
    const float coef = s.avgMs > 1.0f ? std::exp (-dt / (s.avgMs * 0.001f)) : 0.0f;
    const float halfBand = std::pow (2.0f, std::max (0.0f, s.smoothOct) * 0.5f);

    for (size_t i = 0; i < pointHz.size(); ++i)
    {
        const float f = pointHz[i];
        float p;
        const float klo = (f / halfBand) / binHz, khi = (f * halfBand) / binHz;
        if (s.smoothOct > 0.0f && khi - klo >= 1.0f)
        {
            const int a = std::clamp ((int) std::floor (klo), 0, nb - 1);
            const int b = std::clamp ((int) std::ceil (khi), a, nb - 1);
            p = (prefix[(size_t) b + 1] - prefix[(size_t) a]) / (float) (b - a + 1);
        }
        else   // narrower than a bin: interpolate (no staircase in the bass)
        {
            const float pos = f / binHz;
            const int a = std::clamp ((int) pos, 0, nb - 2);
            const float t = std::clamp (pos - (float) a, 0.0f, 1.0f);
            p = power[(size_t) a] + t * (power[(size_t) a + 1] - power[(size_t) a]);
        }
        const float db = 10.0f * std::log10 (p + 1e-20f) + s.slopeDb * std::log2 (f / 1000.0f);
        float& v = avg[i];
        v = (v < -190.0f) ? db : db + coef * (v - db);
        hold[i] = std::max (hold[i], v);
    }
    return true;
}

// ---------------------------------------------------------------- AI check
AiCheck::AiCheck()
{
    window.resize ((size_t) fftSize);
    for (int i = 0; i < fftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) fftSize);
    bm.assign ((size_t) fftSize * 2, 0.0f); bs.assign ((size_t) fftSize * 2, 0.0f);
    fl.assign ((size_t) fftSize, 0.0f); fr.assign ((size_t) fftSize, 0.0f);
}

void AiCheck::reset()
{
    eTotal = eShimmer = eBassM = eBassS = eMid = eSide = fogSum = 0.0;
    fogFrames = frames = 0;
    readPos = -1;
    res = {};
}

void AiCheck::frame (const float* L, const float* R, double sampleRate)
{
    for (int i = 0; i < fftSize; ++i)
    {
        const float w = window[(size_t) i];
        bm[(size_t) i] = 0.5f * (L[i] + R[i]) * w;
        bs[(size_t) i] = 0.5f * (L[i] - R[i]) * w;
    }
    std::fill (bm.begin() + fftSize, bm.end(), 0.0f);
    std::fill (bs.begin() + fftSize, bs.end(), 0.0f);
    fft.performFrequencyOnlyForwardTransform (bm.data(), true);
    fft.performFrequencyOnlyForwardTransform (bs.data(), true);

    const double binHz = sampleRate / fftSize;
    auto bin = [binHz] (double hz) { return std::clamp ((int) std::lround (hz / binHz), 1, fftSize / 2); };
    const int k20 = bin (20.0), k200 = bin (200.0), k400 = bin (400.0), k2k = bin (2000.0),
              k6k = bin (6000.0), k14k = bin (14000.0), kTop = bin (std::min (20000.0, sampleRate * 0.5 - binHz));
    double tot = 0.0, shim = 0.0, bM = 0.0, bS = 0.0, m = 0.0, s = 0.0;
    for (int k = k20; k <= kTop; ++k)
    {
        const double pm = (double) bm[(size_t) k] * bm[(size_t) k], ps = (double) bs[(size_t) k] * bs[(size_t) k];
        m += pm; s += ps; tot += pm + ps;
        if (k >= k6k && k < k14k) shim += pm + ps;
        if (k < k200) { bM += pm; bS += ps; }
    }
    // silence gate: about -75 dBFS mean level in the frame
    const double ref = (double) fftSize * fftSize * 0.25 * 0.375;   // full-scale sine power, Hann window
    if (tot < ref * 3e-8) return;
    eTotal += tot; eShimmer += shim; eBassM += bM; eBassS += bS; eMid += m; eSide += s;
    ++frames;

    // spectral flatness of (mid + side) power, 400 Hz - 2 kHz (only frames with real content there)
    double logSum = 0.0, linSum = 0.0; int cnt = 0;
    for (int k = k400; k < k2k; ++k)
    {
        const double p = (double) bm[(size_t) k] * bm[(size_t) k] + (double) bs[(size_t) k] * bs[(size_t) k] + 1e-20;
        logSum += std::log (p); linSum += p; ++cnt;
    }
    if (cnt > 0 && linSum / cnt > ref * 1e-9)
    {
        fogSum += std::exp (logSum / cnt) / (linSum / cnt);
        ++fogFrames;
    }
    frameSeconds = fftSize / sampleRate;
}

void AiCheck::finish()
{
    res.seconds = (double) frames * frameSeconds;
    if (frames == 0) { res = {}; return; }
    res.shimmerPct = (float) (100.0 * eShimmer / std::max (eTotal, 1e-30));
    res.fog = fogFrames > 0 ? (float) (fogSum / (double) fogFrames) : 0.0f;
    res.mono = eSide < eMid * 1e-6;
    res.bassSM = (float) (eBassS / std::max (eBassM, 1e-30));
    res.sideMidDb = (float) (10.0 * std::log10 (std::max (eSide, 1e-30) / std::max (eMid, 1e-30)));
    res.shimmer = rateShimmer (res.shimmerPct);
    res.fogR = fogFrames > 0 ? rateFog (res.fog) : Rating::none;
    res.bass = eBassM > 1e-12 ? rateBass (res.bassSM) : Rating::none;
    res.sideMid = res.mono ? Rating::none : rateSideMid (res.sideMidDb);
}

bool AiCheck::update (const AnalyzerCapture& cap, int source)
{
    const long long written = cap.totalWritten (source);
    if (readPos < 0 || written - readPos > AnalyzerCapture::ringSize - fftSize)   // first call or fell behind: skip ahead
        readPos = std::max (0LL, written - (long long) fftSize);
    bool changed = false;
    while (written - readPos >= fftSize)
    {
        cap.readStereoAt (source, readPos, fl.data(), fr.data(), fftSize);
        frame (fl.data(), fr.data(), cap.sampleRate);
        readPos += fftSize;
        changed = true;
    }
    if (changed) finish();
    return changed;
}

void AiCheck::analyse (const float* L, const float* R, int n, double sampleRate)
{
    for (int pos = 0; pos + fftSize <= n; pos += fftSize)
        frame (L + pos, (R != nullptr ? R : L) + pos, sampleRate);
    finish();
}

} // namespace clarity
