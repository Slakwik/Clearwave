// Taken from mmCompressor (same author, AGPL-3.0): https://github.com/lichess12345/mmCompressor
#pragma once
// Gain computer: Downward, Upward, Dual with a C1-continuous soft knee (design spec v3.4, 3-4).
// All functions are stateless pure functions.

#include "DspCommon.h"

namespace mmc::gain
{
struct CurveParams
{
    float thresholdDb   = -18.0f;
    float ratio         = 4.0f;
    float kneeDb        = 6.0f;   // effective knee width (after model mapping)
    float upwardFloorDb = -60.0f;
    Direction direction = Direction::Down;
    float upwardRatio   = 0.0f;   // Up and Dual: ratio of the upward branch; <= 0 = same as ratio
};

// x = level relative to the threshold (dB). Returns the gain change in dB.
// Downward: <= 0, Upward: >= 0 (before the +18 dB clamp).
float softKneeGain (float x, float ratio, float kneeDb, bool upward) noexcept;

float downwardGainDb (float inputDb, float thresholdDb, float ratio, float kneeDb) noexcept;
float upwardGainDb (float inputDb, float thresholdDb, float ratio, float kneeDb, float floorDb) noexcept;

// Total gain change depending on the direction (Down / Up / Dual)
float computeGainDb (float inputDb, const CurveParams& p) noexcept;

inline float outputDb (float inputDb, const CurveParams& p) noexcept { return inputDb + computeGainDb (inputDb, p); }
} // namespace mmc::gain
