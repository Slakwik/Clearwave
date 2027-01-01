#pragma once
// Clarity-XL "Enhance" stage: restores what got lost.
//  - Sub:   octave-down synthesis from the low band (flip-flop divider, envelope following)
//  - Low / Mid / High harmonics: 3-band exciter (Linkwitz-Riley split, per-band saturation,
//           only the generated harmonics are added back, parallel)
//  - Air:   bandwidth extension - even harmonics generated around half of the start frequency,
//           high-passed at the start frequency (AIR FREQ), level matched to a natural spectrum
// Zero latency; runs after the spectral engine.

#include <juce_dsp/juce_dsp.h>
#include <vector>

namespace clarity
{

struct EnhanceParams
{
    float sub = 0.0f;        // 0..1
    float subFreq = 80.0f;   // 40..140 Hz (upper limit of the synthesized sub)
    float lowHarm = 0.0f;    // 0..1
    float midHarm = 0.0f;    // 0..1
    float highHarm = 0.0f;   // 0..1
    float air = 0.0f;        // 0..1
    float airFreq = 11000.0f;// 6k..16k
};

class Enhancer
{
public:
    void prepare (double sampleRate, int maxBlock, int numChannels);
    void reset();
    void process (float* const* ch, int numChannels, int numSamples, const EnhanceParams& p);
    static bool isActive (const EnhanceParams& p) noexcept
    {
        return p.sub > 0.001f || p.lowHarm > 0.001f || p.midHarm > 0.001f || p.highHarm > 0.001f || p.air > 0.001f;
    }

private:
    struct Chan
    {
        juce::dsp::LinkwitzRileyFilter<float> lowLP, lowHP, highLP, highHP;   // 200 Hz / 4 kHz split
        juce::dsp::StateVariableTPTFilter<float> subIn, subOut1, subOut2;     // sub path
        juce::dsp::StateVariableTPTFilter<float> airBand, airHP1, airHP2;     // air path
        juce::dsp::StateVariableTPTFilter<float> lowHarmHP, midHarmHP, highHarmHP;
        float prevSub = 0.0f, subSign = 1.0f, subEnv = 0.0f;
        float airDc = 0.0f;
    };
    std::vector<Chan> chans;
    double sr = 44100.0;
    float lastSubFreq = -1.0f, lastAirFreq = -1.0f;
    float envAtk = 0.0f, envRel = 0.0f;
};

} // namespace clarity
