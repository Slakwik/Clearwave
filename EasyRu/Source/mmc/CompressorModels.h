// Taken from mmCompressor (same author, AGPL-3.0): https://github.com/lichess12345/mmCompressor
#pragma once
// The six compressor models: ballistics, curve shaping and saturation (design spec v3.4, 5.3, 6, 6.1).
//
// Model profile v1 (documented decision on section 17 "Knee / Curve Trim"):
// effective knee width = knee * kneeScale + kneeOffsetDb  (clamped to 0..48 dB)
// Digital, VCA, PWM: knee = control value
// FET:  knee + 4 dB      -> progressive onset of the ratio
// Opto: knee * 1.5 + 6 dB -> wide soft knee
// Tube: knee * 2 + 12 dB  -> continuously curved characteristic, ratio rises with level
// The quadratic knee stays C1-continuous in every case.

#include "DspCommon.h"

namespace mmc::models
{
enum class Ballistics
{
    Exponential,       // Digital, PWM
    LinearRelease,     // VCA: release at a constant dB rate
    ProgramDependent,  // FET: release adapts to the signal duration
    ProgramSoft,       // Tube / Vari-Mu: softer, program dependent
    OptoTwoStage       // Opto: S-curve attack, two-stage release
};

struct ModelProfile
{
    Ballistics ballistics;
    float attackScale;     // factor on the attack control
    float releaseScale;    // factor on the release control
    float kneeScale;
    float kneeOffsetDb;
    float programFastScale; // program dependent: release factor for short transients
    float programSlowScale; // program dependent: release factor for sustained signals
    bool lookahead;         // look-ahead available (fast, clean detectors); off for Opto and Tube,
                            // whose character comes from letting the first transient through
};

const ModelProfile& profile (CompressorType type) noexcept;

float effectiveKneeDb (CompressorType type, float kneeParamDb) noexcept;

bool hasSaturation (CompressorType type) noexcept;

inline bool supportsLookahead (CompressorType type) noexcept { return profile (type).lookahead; }

// Static saturation curve (without DC handling). Digital/PWM: identity(x).
float saturationCurve (CompressorType type, float x) noexcept;

// Opto: times of the two-stage release (documented decision on section 17)
// fast part 30..50 ms, tail 300..800 ms, both mapped logarithmically from the release control;
// weighting 60 % fast / 40 % tail.
constexpr float kOptoFastWeight = 0.6f;
float optoFastMs (float releaseMs) noexcept;
float optoSlowMs (float releaseMs) noexcept;

// Saturation including DC control: the DC blocker (5 Hz) acts only on the difference
// sat(x) - x, i.e. only on the generated harmonics. The undistorted signal stays untouched.
class SaturationStage
{
public:
    void prepare (double sampleRate) noexcept;
    void reset() noexcept { x1 = y1 = 0.0f; }

    inline float process (CompressorType type, float x) noexcept
    {
        if (! hasSaturation (type))
            return x;
        const float d = saturationCurve (type, x) - x;
        const float hp = d - x1 + r * y1;
        x1 = d;
        y1 = flushDenormal (hp);
        return x + hp;
    }

private:
    float r = 0.9995f;
    float x1 = 0.0f, y1 = 0.0f;
};
} // namespace mmc::models
