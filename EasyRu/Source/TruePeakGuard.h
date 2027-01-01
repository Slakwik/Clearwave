#pragma once
// True-peak ceiling guard (1.5.9) - the last stage of the plugin (after Volume Out).
//
// Why: the OUT CLIP sits inside the SHAPER; Stereo, Auto Gain and Volume Out come after it and raised the
// output up to ~6 dB above its ceiling (measured, CLARITY_CLIPSTUDY). 1.5.8 added a sample-peak clamp at the
// end; that clamp aliases when it works hard and lets inter-sample peaks through.
//
// How (literature):
//  - True peak per ITU-R BS.1770 Annex 2: 4x polyphase interpolation (64-tap Kaiser sinc, same design as the
//    loudness meter), the peak of the interpolated values is the true-peak estimate.
//  - The gain is not clipped but computed: required gain g = ceiling / truePeak, a sliding minimum over the
//    look-ahead window W and a box average over W give a smooth gain that reaches g exactly when the delayed
//    peak arrives (the same look-ahead method as the OUT CLIP limiter). A smooth gain creates no harmonics, so
//    there is no aliasing (cf. Slate Digital "How we designed the Bus Clipper": true-peak limiter after the
//    oversampled clipper; Esqueda/Bilbao/Valimaki, IEEE TSP 2016, on aliasing and overshoot of clipping).
//  - A final clamp at the ceiling catches the estimation error of the interpolator (normally inactive).
// Latency is constant (detector delay + W - 1), also while the guard is off, so the host compensation never
// changes. Below the ceiling the signal passes unchanged (gain exactly 1, pure delay).

#include <array>
#include <vector>

namespace clarity
{

class TruePeakGuard
{
public:
    void prepare (double sampleRate, int numChannels);
    void reset() noexcept;
    // ceilingDb: OUT CLIP ceiling; active = OUT CLIP on (otherwise pure delay)
    void process (float* const* ch, int nch, int n, bool active, float ceilingDb) noexcept;
    int getLatencySamples() const noexcept { return latency; }
    float lastGainDb() const noexcept { return shownGainDb; }

    static constexpr int phases = 4, taps = 16;
    static inline bool testHardClamp = false;   // tests only: behave like the 1.5.8 sample clamp (for comparison)   // 4x, 16 taps per phase (64-tap prototype)

private:
    float truePeak (int c, float x) noexcept;

    double sr = 48000.0;
    int nc = 2, W = 48, latency = 55, detDelay = taps / 2;
    std::array<std::array<float, taps>, phases> coef {};
    std::array<std::array<float, 2 * taps>, 2> hist {};
    std::array<int, 2> hpos {};

    // sliding minimum (monotonic deque) + box average of the min-hold
    std::vector<float> dqVal; std::vector<long long> dqIdx; int dqHead = 0, dqTail = 0;
    std::vector<float> mHist; double boxSum = 0.0; int mPos = 0;
    long long t = 0;
    float g = 1.0f, rel = 0.999f;
    // signal delay line (latency samples) per channel
    std::array<std::vector<float>, 2> sig; int sPos = 0;
    float shownGainDb = 0.0f;
};

} // namespace clarity
