// Taken from mmCompressor (same author, AGPL-3.0): https://github.com/lichess12345/mmCompressor
#pragma once
// Shared DSP conventions (design spec v3.4, section 3.1).
// Levels, threshold and gain changes are kept in dB internally:
// negative gain = cut, positive gain = boost.

#include <algorithm>
#include <cmath>

namespace mmc
{
// ---- Mandatory numeric constants (v3.4) ----
constexpr float kMinDb         = -160.0f;  // lower bound for log10
constexpr float kMinLinear     = 1.0e-8f;  // ≈ -160 dB
constexpr float kMinTimeMs     = 0.01f;    // shortest attack
constexpr float kEpsilonKnee   = 1.0e-6f;
constexpr float kMaxUpwardGain = 18.0f;
constexpr float kMinRatio      = 1.0f;
constexpr float kMaxRatio      = 20.0f;

// ---- Further constants of this implementation ----
constexpr float kMaxDb                  = 120.0f; // upper clamp (Inf guard)
constexpr float kMaxKneeDb              = 48.0f;  // effective knee width after model mapping
constexpr float kRmsTimeMs              = 10.0f;  // RMS time constant (5.1)
constexpr float kFeedbackMaxStepDb48k   = 1.0f;   // Feed-Back stability limit: dB per sample at 48 kHz
constexpr float kAutoGainMaxBoostDb     = 18.0f;
constexpr float kAutoGainMaxCutDb       = -12.0f;
constexpr float kAutoGainFreezeDb       = -50.0f;
constexpr float kTransitionMs           = 10.0f;  // crossfade for discrete changes (5-20 ms)
constexpr float kOversamplingFadeMs     = 12.0f;  // crossfade for oversampling changes (8-16 ms)
constexpr float kFlagFadeMs             = 10.0f;  // Diff / SC Listen / auto gain on/off
constexpr float kParamSmoothMs          = 20.0f;  // continuous parameters
constexpr int   kMaxChannels            = 2;

// Look-ahead choices (ms), index = parameter value. The largest one is always part of the
// constant latency, so switching never changes what the host has to compensate.
constexpr float kLookaheadMs[]          = { 0.0f, 0.5f, 1.0f, 2.0f };
constexpr int   kNumLookahead           = 4;
constexpr float kMaxLookaheadMs         = kLookaheadMs[kNumLookahead - 1];

enum class CompressorType : int { Digital = 0, VCA, FET, Opto, Tube, PWM };
enum class Direction      : int { Down = 0, Up, Dual };
enum class Topology       : int { FeedForward = 0, FeedBack };
enum class StereoMode     : int { Classic = 0, MS };
enum class ScSource       : int { Internal = 0, External };
enum class AutoGainSpeed  : int { Fast = 0, Med, Slow };

constexpr int kNumTypes = 6;

inline float sanitize (float v, float fallback = 0.0f) noexcept
{
    return std::isfinite (v) ? v : fallback;
}

// Linear -> dB, guarded against 0, NaN and Inf.
inline float linToDb (float linear) noexcept
{
    const float a = std::abs (linear);
    if (std::isnan (a) || a <= kMinLinear) return kMinDb;
    if (std::isinf (a))                    return kMaxDb;
    return std::clamp (20.0f * std::log10 (a), kMinDb, kMaxDb);
}

// dB -> linear. NaN is treated as neutral (0 dB), Inf is clamped.
inline float dbToLin (float db) noexcept
{
    if (std::isnan (db)) return 1.0f;
    db = std::clamp (db, kMinDb, kMaxDb);
    return std::pow (10.0f, db / 20.0f);
}

// Time coefficient of a one-pole smoother (5.2): y = c*y + (1-c)*x
inline float makeCoeff (float timeMs, float sampleRate) noexcept
{
    const float t  = std::max (sanitize (timeMs, kMinTimeMs), kMinTimeMs) * 0.001f;
    const float sr = std::max (sanitize (sampleRate, 48000.0f), 1.0f);
    return std::exp (-1.0f / (t * sr));
}

inline float lerp (float a, float b, float t) noexcept { return a + t * (b - a); }

inline float flushDenormal (float x) noexcept { return std::abs (x) < 1.0e-20f ? 0.0f : x; }

// Normalised value in [0,1] from a logarithmic range (for model profiles)
inline float logNorm (float v, float lo, float hi) noexcept
{
    v = std::clamp (sanitize (v, lo), lo, hi);
    return std::log (v / lo) / std::log (hi / lo);
}
} // namespace mmc
