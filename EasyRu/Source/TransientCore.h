#pragma once
// Transient / sustain analysis and gain, shared by every place that needs it (1.5).
// Differential envelopes on a (linked) level:
//   onset = fast vs. slow attack  -> how much "attack" is happening right now (dB, >= 0)
//   tail  = long vs. short release -> how much "sustain" is hanging on (dB, >= 0)
// mask() gives 0 (sustain) .. 1 (transient) for the MATRIX trans/sus weighting,
// gain() the attack / sustain shaping gain (same curve as the 1.4 transient shaper).

#include <algorithm>
#include <cmath>

namespace clarity
{

class TransientCore
{
public:
    void prepare (double rate) noexcept
    {
        auto coef = [rate] (double ms) { return (float) std::exp (-1.0 / (0.001 * ms * rate)); };
        aFast = coef (0.1); aSlow = coef (15.0);
        rFast = coef (50.0); rShort = coef (30.0); rLong = coef (300.0);
        smooth = coef (0.2);
        preparedRate = rate;
        reset();
    }
    void reset() noexcept { eFast = eSlow = eHold = eShort = 0.0f; g = 1.0f; }
    double rate() const noexcept { return preparedRate; }

    void feed (float level) noexcept
    {
        follow (eFast, level, aFast, rFast);
        follow (eSlow, level, aSlow, rFast);
        follow (eHold, level, aFast, rLong);
        follow (eShort, level, aFast, rShort);
    }
    float onsetDb() const noexcept { return std::clamp (20.0f * std::log10 ((eFast + eps) / (eSlow + eps)), 0.0f, 24.0f); }
    float tailDb() const noexcept  { return std::clamp (20.0f * std::log10 ((eHold + eps) / (eShort + eps)), 0.0f, 24.0f); }
    float mask() const noexcept    { return std::clamp (onsetDb() / 6.0f, 0.0f, 1.0f); }

    // attack / sustain -1..1; smoothed linear gain, exactly 1 when both are 0 and the gain has settled
    float gain (float attack, float sustain) noexcept
    {
        const bool on = std::abs (attack) > 1e-4f || std::abs (sustain) > 1e-4f;
        float target = 1.0f;
        if (on)
        {
            const float db = std::clamp (attack * onsetDb() * 0.75f + sustain * tailDb() * 0.75f, -18.0f, 18.0f);
            target = std::pow (10.0f, db / 20.0f);
        }
        g = target + smooth * (g - target);
        if (! on && std::abs (g - 1.0f) < 1e-6f) g = 1.0f;
        return g;
    }

private:
    static void follow (float& e, float x, float a, float r) noexcept { e = x + (x > e ? a : r) * (e - x); }
    static constexpr float eps = 1e-6f;
    float aFast = 0, aSlow = 0, rFast = 0, rShort = 0, rLong = 0, smooth = 0;
    float eFast = 0, eSlow = 0, eHold = 0, eShort = 0, g = 1.0f;
    double preparedRate = 0.0;
};

} // namespace clarity
