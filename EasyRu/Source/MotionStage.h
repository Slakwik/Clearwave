#pragma once
// Clarity-XL "Motion" stage (base rate, linear processing):
//  4-band split with the global band-filter character (min phase / analog / mixed / linear).
//  Per band (individually switchable) and per channel:
//   - Motion: slow random drift of a first-order allpass (phase) and gain, independent L/R
//   - Spread: static L/R offset of the allpass (width / separation within the band)
//   - Lean:   per-band left/right preference without hard panning
//   - Level
// Neutral settings = pure latency-matched delay. Activity changes are crossfaded.

#include "Crossover.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <random>
#include <vector>

namespace clarity
{

struct BandMotion
{
    bool  on = true;
    float motion = 0.0f;   // 0..1
    float spread = 0.0f;   // 0..1
    float lean   = 0.0f;   // -1..+1 (left .. right)
    float levelDb = 0.0f;  // -12..+12
};

struct FilterCfg
{
    XoverMode mode = XoverMode::Mixed;
    float mixHz = 250.0f;
    int slope = 4;
};

struct MotionParams
{
    std::array<BandMotion, 4> band {};
    std::array<float, 3> xoverHz { 150.0f, 1200.0f, 6000.0f };
    float rateHz = 0.4f;
    FilterCfg filter;
    bool enabled = true;
};

class MotionStage
{
public:
    void prepare (double sampleRate, int maxBlock, int numChannels, int firLength, int firBlock);
    void reset();
    int  getLatency() const noexcept { return split.getLatency(); }
    void process (float* const* ch, int numChannels, int numSamples, const MotionParams& p);

    static bool needsBands (const MotionParams& p) noexcept;
    float getDrift (int band, int ch) const noexcept { return drift[(size_t) band][(size_t) std::min (ch, 1)].load(); }

private:
    struct Smooth1
    {
        float from = 0, to = 0, phase = 1;
        float next (float inc, std::mt19937& rng)
        {
            phase += inc;
            if (phase >= 1.0f)
            {
                phase -= 1.0f; from = to;
                to = std::uniform_real_distribution<float> (-1.0f, 1.0f) (rng);
            }
            const float t = 0.5f - 0.5f * std::cos (phase * juce::MathConstants<float>::pi);
            return from + (to - from) * t;
        }
    };
    struct BandState { float apX = 0, apY = 0; Smooth1 phaseRnd, gainRnd; };
    struct Chan { std::array<BandState, 4> b; std::mt19937 rng; };

    void processChunk (float* const* ch, int nc, int off, int n, const MotionParams& p);

    BandSplitter split;
    std::vector<Chan> chans;
    std::vector<std::vector<float>> bypassDly;      // pure delay (neutral path)
    int dpos = 0;
    std::array<std::vector<std::vector<float>>, 4> bandBuf;   // [band][ch][maxBlock]
    int maxBlk = 512, numCh = 2;
    double rate = 48000.0;
    float wet = 0.0f;                                // crossfade state neutral <-> active
    std::array<std::array<std::atomic<float>, 2>, 4> drift {};
};

} // namespace clarity
