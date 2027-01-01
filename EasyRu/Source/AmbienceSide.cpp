#include "AmbienceSide.h"
#include <cmath>

namespace clarity
{

void AmbienceSide::prepare (double sampleRate, int fftSize, int totalLatency)
{
    assert ((fftSize & (fftSize - 1)) == 0 && totalLatency >= fftSize);
    sr = sampleRate; N = fftSize; hop = N / 4; extra = totalLatency - N;
    int order = 0; while ((1 << order) < N) ++order;
    fft = std::make_unique<RealFft> (order);
    window.resize ((size_t) N);
    for (int i = 0; i < N; ++i)   // periodic sqrt-Hann, used for analysis and synthesis
        window[(size_t) i] = (float) std::sin (3.14159265358979323846 * (double) i / (double) N);
    // ~150 ms averaging: long enough for a stable coherence estimate, short enough to follow the music
    smooth = (float) std::exp (-(double) hop / (0.15 * sr));
    const auto n = (size_t) N, b = (size_t) getNumBins();
    inL.assign (n, 0.0f); inR = inL; frameL = inL; frameR = inL;
    ola.assign (n + (size_t) extra, 0.0f);
    lr.assign (b, 0.0f); li = lr; rr = lr; ri = lr;
    toneCurve.assign (b, 1.0f);
    pL.assign (b, 0.0f); pR = pL; xRe = pL; xIm = pL; room = pL;
    reset();
}

void AmbienceSide::reset()
{
    for (auto* v : { &inL, &inR, &ola, &pL, &pR, &xRe, &xIm }) std::fill (v->begin(), v->end(), 0.0f);
    pos = olaPos = fill = tail = 0;
    running = false;
}

void AmbienceSide::frame() noexcept
{
    if (! running)   // (re)start: forget old statistics; a single frame is fully coherent = no room signal yet
    {
        for (auto* v : { &pL, &pR, &xRe, &xIm }) std::fill (v->begin(), v->end(), 0.0f);
        running = true;
    }
    const int first = N - pos;   // the ring starts at its oldest sample
    for (int i = 0; i < first; ++i)
    {
        frameL[(size_t) i] = inL[(size_t) (pos + i)] * window[(size_t) i];
        frameR[(size_t) i] = inR[(size_t) (pos + i)] * window[(size_t) i];
    }
    for (int i = first; i < N; ++i)
    {
        frameL[(size_t) i] = inL[(size_t) (i - first)] * window[(size_t) i];
        frameR[(size_t) i] = inR[(size_t) (i - first)] * window[(size_t) i];
    }
    fft->forward (frameL.data(), lr.data(), li.data());
    fft->forward (frameR.data(), rr.data(), ri.data());

    const size_t bins = (size_t) getNumBins();
    const float a = smooth, b = 1.0f - smooth;
    for (size_t k = 0; k < bins; ++k)
    {
        pL[k]  = a * pL[k]  + b * (lr[k] * lr[k] + li[k] * li[k]);
        pR[k]  = a * pR[k]  + b * (rr[k] * rr[k] + ri[k] * ri[k]);
        xRe[k] = a * xRe[k] + b * (lr[k] * rr[k] + li[k] * ri[k]);
        xIm[k] = a * xIm[k] + b * (li[k] * rr[k] - lr[k] * ri[k]);
    }
    for (size_t k = 0; k < bins; ++k)
    {
        const float d = pL[k] - pR[k], sum = pL[k] + pR[k] + 1.0e-20f;   // silence -> 0 / tiny: S is 0 there as well
        const float direct = std::sqrt (d * d + 4.0f * (xRe[k] * xRe[k] + xIm[k] * xIm[k])) / sum;
        room[k] = std::max (0.0f, 1.0f - direct);
    }
    // light smoothing over frequency (no isolated bins, no "musical noise"); 0.5: S = (L - R) / 2
    for (size_t k = 0; k < bins; ++k)
    {
        const float lo = room[k > 0 ? k - 1 : 0], hi = room[k + 1 < bins ? k + 1 : k];
        const float g = 0.5f * (0.25f * lo + 0.5f * room[k] + 0.25f * hi) * toneCurve[k];
        lr[k] = g * (lr[k] - rr[k]);
        li[k] = g * (li[k] - ri[k]);
    }
    fft->inverse (lr.data(), li.data(), frameL.data());

    const int size = (int) ola.size();
    for (int i = 0, j = (olaPos + extra) % size; i < N; ++i)   // window^2 sums to 2 at 75 % overlap
    {
        ola[(size_t) j] += 0.5f * frameL[(size_t) i] * window[(size_t) i];
        if (++j >= size) j = 0;
    }
    tail = size;
}

} // namespace clarity
