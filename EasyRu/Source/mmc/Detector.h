// Taken from mmCompressor (same author, AGPL-3.0): https://github.com/lichess12345/mmCompressor
#pragma once
// Peak/RMS detector with model-dependent ballistics (design spec v3.4, 5) and channel link (7).
//
// Ballistics work on the detector level in dB ("log-domain detector"): attack when the
// current level is above the envelope, release otherwise (direction decided per sample).
// The gain computer then evaluates the smoothed envelope statically. For stationary
// signals the curve therefore yields exactly the formula values of section 3.

#include "DspCommon.h"
#include "CompressorModels.h"

namespace mmc
{
class LevelDetector
{
public:
    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    // Per block: set model and times (computes the coefficients)
    // autoRelease (Clarity-XL 1.5.1): dual-envelope auto release, see Detector.cpp
    // fastReleaseMs > 0 sets the fast stage of the auto release (e.g. from a crest-factor law), else release x 0.25
    void configure (CompressorType type, float attackMs, float releaseMs, bool autoRelease = false, float fastReleaseMs = 0.0f) noexcept;

    // One detector sample (already filtered by emphasis/EQ) -> envelope in dB
    float process (float detectorSample, float peakRmsBlend) noexcept;

    float getEnvelopeDb() const noexcept { return env; }

private:
    float sampleRate = 48000.0f;
    models::Ballistics ballistics = models::Ballistics::Exponential;

    // coefficients
    float rmsCoeff = 0.0f;
    float attCoeff = 0.0f, relCoeff = 0.0f;
    float relFastCoeff = 0.0f, relSlowCoeff = 0.0f; // program dependent
    float sustainCoeff = 0.0f;
    float linearReleaseDbPerSample = 0.0f;          // VCA
    float optoAttCoeff = 0.0f, optoFastCoeff = 0.0f, optoSlowCoeff = 0.0f;

    // state
    float rmsPower = 0.0f;
    float env = kMinDb;
    float sustain = 0.0f;
    float optoStage = kMinDb, optoFast = kMinDb, optoSlow = kMinDb;
    // auto release (dual envelope)
    bool autoRel = false;
    float dualSlow = kMinDb, dualFastRelCoeff = 0.0f, dualSlowAttCoeff = 0.0f, dualSlowRelCoeff = 0.0f;
};

// Channel link 0..1 (0 = independent, 1 = fully linked); mixed linearly in dB (7)
inline float linkLevelDb (float independentDb, float maxLevelDb, float linkAmount) noexcept
{
    return independentDb + linkAmount * (maxLevelDb - independentDb);
}
} // namespace mmc
