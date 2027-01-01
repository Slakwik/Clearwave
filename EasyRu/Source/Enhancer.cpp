#include "Enhancer.h"
#include <cmath>

namespace clarity
{

using LR  = juce::dsp::LinkwitzRileyFilterType;
using SVF = juce::dsp::StateVariableTPTFilterType;

void Enhancer::prepare (double sampleRate, int maxBlock, int numChannels)
{
    sr = sampleRate > 0 ? sampleRate : 44100.0;
    chans.clear();
    chans.resize ((size_t) std::max (1, numChannels));
    juce::dsp::ProcessSpec spec { sr, (juce::uint32) std::max (1, maxBlock), 1 };

    for (auto& c : chans)
    {
        auto lr = [&] (juce::dsp::LinkwitzRileyFilter<float>& f, LR t, float hz) { f.prepare (spec); f.setType (t); f.setCutoffFrequency (hz); };
        lr (c.lowLP, LR::lowpass, 200.0f);   lr (c.lowHP, LR::highpass, 200.0f);
        lr (c.highLP, LR::lowpass, 4000.0f); lr (c.highHP, LR::highpass, 4000.0f);

        auto svf = [&] (juce::dsp::StateVariableTPTFilter<float>& f, SVF t, float hz, float q = 0.7071f)
        { f.prepare (spec); f.setType (t); f.setCutoffFrequency (hz); f.setResonance (q); };
        svf (c.subIn,   SVF::lowpass, 160.0f);
        svf (c.subOut1, SVF::lowpass, 80.0f);
        svf (c.subOut2, SVF::lowpass, 80.0f);
        svf (c.airBand, SVF::bandpass, 5000.0f, 0.6f);
        svf (c.airHP1,  SVF::highpass, 11000.0f);
        svf (c.airHP2,  SVF::highpass, 11000.0f);
        svf (c.lowHarmHP,  SVF::highpass, 70.0f);
        svf (c.midHarmHP,  SVF::highpass, 400.0f);
        svf (c.highHarmHP, SVF::highpass, 6000.0f);
    }
    envAtk = std::exp (-1.0f / (0.005f * (float) sr));
    envRel = std::exp (-1.0f / (0.080f * (float) sr));

    lastSubFreq = lastAirFreq = -1.0f;
    reset();
}

void Enhancer::reset()
{
    for (auto& c : chans)
    {
        c.lowLP.reset(); c.lowHP.reset(); c.highLP.reset(); c.highHP.reset();
        c.subIn.reset(); c.subOut1.reset(); c.subOut2.reset();
        c.airBand.reset(); c.airHP1.reset(); c.airHP2.reset();
        c.lowHarmHP.reset(); c.midHarmHP.reset(); c.highHarmHP.reset();
        c.prevSub = 0.0f; c.subSign = 1.0f; c.subEnv = 0.0f; c.airDc = 0.0f;
    }
}

// Air Regen level: at 100 % the rebuilt top octave sits about 8 dB below the 8-16 kHz band of the
// input, i.e. a natural continuation of the spectrum (was 1.2 = about -19 dB, barely audible).
static constexpr float kAirGain = 3.0f;

// Asymmetric soft saturation (odd + even harmonics), unity gain for small signals.
// Returns only the generated harmonics: odd (tanh) + even (squared, DC removed later by HPF).
static inline float harmonics (float x, float drive) noexcept
{
    const float odd  = std::tanh (drive * x) / drive - x;
    const float even = 0.15f * drive * x * x;
    return odd + even;
}

void Enhancer::process (float* const* ch, int numChannels, int numSamples, const EnhanceParams& p)
{
    if (! isActive (p)) return;

    if (std::abs (p.subFreq - lastSubFreq) > 0.5f || std::abs (p.airFreq - lastAirFreq) > 1.0f)
    {
        for (auto& c : chans)
        {
            c.subIn.setCutoffFrequency (std::min (2.0f * p.subFreq, 300.0f));
            c.subOut1.setCutoffFrequency (p.subFreq);
            c.subOut2.setCutoffFrequency (p.subFreq);
            const float af = std::min (p.airFreq, (float) sr * 0.45f);
            c.airHP1.setCutoffFrequency (af);
            c.airHP2.setCutoffFrequency (af);
            // the rectifier doubles the frequency: take the source from half of the start frequency
            c.airBand.setCutoffFrequency (std::clamp (0.5f * af, 3000.0f, 9000.0f));
        }
        lastSubFreq = p.subFreq; lastAirFreq = p.airFreq;
    }

    const float dLow = 2.0f + 8.0f * p.lowHarm, dMid = 2.0f + 8.0f * p.midHarm, dHigh = 2.0f + 8.0f * p.highHarm;
    const int nc = std::min (numChannels, (int) chans.size());

    for (int c = 0; c < nc; ++c)
    {
        auto& st = chans[(size_t) c];
        float* d = ch[c];
        for (int i = 0; i < numSamples; ++i)
        {
            const float x = d[i];
            float add = 0.0f;

            // --- 3-band harmonic exciter ------------------------------------
            if (p.lowHarm > 0.001f || p.midHarm > 0.001f || p.highHarm > 0.001f)
            {
                const float low  = st.lowLP.processSample (0, x);
                const float rest = st.lowHP.processSample (0, x);
                const float mid  = st.highLP.processSample (0, rest);
                const float high = st.highHP.processSample (0, rest);
                if (p.lowHarm  > 0.001f) add += st.lowHarmHP.processSample  (0, harmonics (low,  dLow))  * p.lowHarm  * 1.5f;
                if (p.midHarm  > 0.001f) add += st.midHarmHP.processSample  (0, harmonics (mid,  dMid))  * p.midHarm  * 1.5f;
                if (p.highHarm > 0.001f) add += st.highHarmHP.processSample (0, harmonics (high, dHigh)) * p.highHarm * 1.5f;
            }

            // --- sub-octave synthesis ----------------------------------------
            if (p.sub > 0.001f)
            {
                const float s = st.subIn.processSample (0, x);
                const float a = std::abs (s);
                st.subEnv = a + (a > st.subEnv ? envAtk : envRel) * (st.subEnv - a);
                const float hyst = 0.05f * st.subEnv;
                if (st.prevSub <= -hyst && s > hyst) st.subSign = -st.subSign;   // divide by two
                if (s > hyst || s < -hyst) st.prevSub = s;
                const float sq = st.subSign * st.subEnv;
                const float sub = st.subOut2.processSample (0, st.subOut1.processSample (0, sq));
                add += sub * p.sub * 0.9f;
            }

            // --- air: bandwidth extension --------------------------------------
            if (p.air > 0.001f)
            {
                const float b = st.airBand.processSample (0, x);
                const float r = std::abs (b);
                st.airDc += 0.001f * (r - st.airDc);
                const float h = st.airHP2.processSample (0, st.airHP1.processSample (0, r - st.airDc));
                add += h * p.air * kAirGain;
            }

            float y = x + add;

            d[i] = y;
        }
    }
}

} // namespace clarity
