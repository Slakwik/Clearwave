#pragma once
// Splits the side signal into "panned" and "room" for the WIDTH control (1.0.4).
//  Plain width scales the whole side signal. The pan position of a source is its side / mid ratio, so every panned
//  source moves with it (outwards above 100 %, inwards below), and hard-panned ones get an anti-phase copy on the
//  opposite side. This stage returns only the diffuse part of the side signal (reverb, room, decorrelated layers).
//  StereoTools adds (width - 1) times that signal, so the room gets wider or narrower while panned sources stay put.
//
//  Per STFT bin, with smoothed powers PL, PR and cross power PLR:
//    direct share = sqrt ((PL - PR)^2 + 4 |PLR|^2) / (PL + PR)     (1 = one panned source, 0 = fully diffuse)
//    room side    = (1 - direct share) * S * tone
//  The 'tone' curve carries the side EQ, the air band and the bass-mono high pass.
//  Latency = fftSize. It runs in parallel to the linear-phase FIRs of StereoTools, so no latency is added.

#include "RealFft.h"
#include <memory>
#include <vector>

namespace clarity
{

class AmbienceSide
{
public:
    void prepare (double sampleRate, int fftSize, int totalLatency);   // totalLatency >= fftSize (the rest is padded)
    void reset();
    int  getNumBins() const noexcept { return N / 2 + 1; }
    double binHz (int k) const noexcept { return (double) k * sr / (double) N; }
    std::vector<float>& tone() noexcept { return toneCurve; }          // [getNumBins()]

    // One sample in, one delayed room-side sample out. While 'active' is false only the input history is kept
    // (almost free); switching on starts the analysis from "everything is direct", so the effect fades in smoothly.
    inline float push (float l, float r, bool active) noexcept
    {
        inL[(size_t) pos] = l; inR[(size_t) pos] = r;
        if (++pos >= N) pos = 0;
        float out = 0.0f;
        if (tail > 0)
        {
            out = ola[(size_t) olaPos];
            ola[(size_t) olaPos] = 0.0f;
            --tail;
        }
        if (++olaPos >= (int) ola.size()) olaPos = 0;
        if (++fill >= hop) { fill = 0; if (active) frame(); else running = false; }
        return out;
    }

private:
    void frame() noexcept;

    double sr = 48000.0;
    int N = 0, hop = 0, extra = 0, pos = 0, olaPos = 0, fill = 0, tail = 0;
    bool running = false;
    float smooth = 0.9f;
    std::unique_ptr<RealFft> fft;
    std::vector<float> window, inL, inR, ola, frameL, frameR, lr, li, rr, ri, toneCurve;
    std::vector<float> pL, pR, xRe, xIm, room;
};

} // namespace clarity
