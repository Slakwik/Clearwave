#pragma once
// Character chain (constant latency for every setting):
//   Resynthesis (oversampled lane) -> Motion (base rate, band filters) -> Shaper (bands
//   oversampled, ADAA, look-ahead clipper)
// Oversampling lanes 1x/2x/4x/8x are all padded to the slowest one, so live <-> render
// switching never changes the plugin latency.

#include "Enhancer.h"
#include "MotionStage.h"
#include "Shaper.h"
#include "DelayLine.h"
#include <array>
#include <atomic>
#include <memory>

namespace clarity
{

class CharacterChain
{
public:
    static constexpr int numLanes = 4;   // 1x 2x 4x 8x

    // live: no oversampling lanes, IIR band filters, no output look-ahead (a few samples of latency)
    void prepare (double sampleRate, int maxBlock, int numChannels, bool live = false);
    bool isLive() const noexcept { return liveMode; }
    int  getLatencySamples() const noexcept { return enhMax + motion.getLatency() + shaper.getLatency(); }

    void process (juce::AudioBuffer<float>& buffer, int numChannels, int laneIndex,
                  const EnhanceParams& ep, bool enhanceOn, const MotionParams& mp,
                  const ShaperParams& sp, bool active);

    float getDrift (int band, int ch) const noexcept { return motion.getDrift (band, ch); }
    float getSuggestedLookMs() const noexcept { return shaper.getSuggestedLookMs(); }
    float takeShaperDynDb (int band) noexcept { return shaper.takeDynDb (band); }
    // band-filter FIR length for a sample rate (~43 ms window -> fine low-end resolution)
    static constexpr int firPartition = 128;   // partition of the linear-phase FIRs (latency += partition)
    static constexpr int liveLane = 1;   // LIVE always runs 2x with an IIR half-band (1.5.0)
    static int firLengthFor (double sr) noexcept { return sr > 100000.0 ? 8192 : (sr > 50000.0 ? 4096 : 2048); }

private:
    struct Lane
    {
        std::unique_ptr<juce::dsp::Oversampling<float>> os;
        Enhancer enhancer;
        DelayLine pad;
        int latency = 0;
    };
    std::array<Lane, numLanes> lanes;
    MotionStage motion;
    ShaperStage shaper;
    int enhMax = 0, numCh = 2;
    bool liveMode = false;
};

} // namespace clarity
