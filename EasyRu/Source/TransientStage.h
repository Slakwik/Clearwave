#pragma once
// TRANSIENT stage (1.4.0): onset de-click + transient shaper, constant latency.
//
// De-click (AI artefact #7, "syllable snaps"): the signal is split at 2.5 kHz with a linear-phase
// complementary FIR (low = FIR low pass, high = delayed input - low). Per channel, the high band's
// fast envelope is compared with its level before the event. A run above the threshold counts as a
// click only if it is short (<= 3 ms) and the level falls back to where it was; then only the high
// band of that run is lowered (0.5 ms raised-cosine ramps). Longer events (hi-hats, consonants)
// are left alone, and so are broadband onsets (1.5.0): if the band below the split rises at the
// same moment, it is a real transient (drum hit, pluck, click track), not a codec snap. Gain 1
// passes the delayed input bit-exactly.
//
// Shaper: stereo-linked envelope followers. Attack = fast minus slow envelope (onsets),
// Sustain = slow-release minus fast-release envelope (tails). 0.5 ms look-ahead.
// Attack = Sustain = 0 passes the delayed input bit-exactly.

#include <algorithm>
#include <array>
#include <cstddef>
#include <atomic>
#include <vector>

namespace clarity
{

struct TransientParams
{
    bool  declickOn = false;
    float declickAmount = 0.7f;   // 0..1: how far a click is pulled down towards its surroundings
    float declickSens   = 0.5f;   // 0..1: higher finds smaller clicks
    // 1.5: the full-band transient shaper moved into the SHAPER hub (attack / sustain per band)
};

class TransientStage
{
public:
    void prepare (double sampleRate, int maxChannels);
    void reset();
    // in place; active = false passes the delayed input (bypass / delta)
    void process (float* const* ch, int nch, int n, const TransientParams& p, bool active) noexcept;
    int getLatencySamples() const noexcept { return latency; }
    int clicksFound() const noexcept { return clickCount.load(); }   // since prepare (GUI)

private:
    struct Ring
    {
        std::vector<float> d; int pos = 0;
        void prepare (int len) { d.assign ((size_t) std::max (1, len), 0.0f); pos = 0; }
        // push x, return the value pushed len samples ago
        float push (float x) noexcept { const float y = d[(size_t) pos]; d[(size_t) pos] = x; if (++pos >= (int) d.size()) pos = 0; return y; }
    };

    struct DeclickChannel
    {
        std::vector<float> firHist; int firPos = 0;   // mirrored history for the FIR
        Ring xDelay;                                  // input delayed by firDelay (aligned with the low band)
        Ring xOut;                                    // aligned input delayed further by look-ahead
        Ring hpOut;                                   // high band delayed by look-ahead
        std::vector<float> gain; int gainPos = 0;     // gain for the high band, written ahead, read look-ahead later
        float fastEnv = 0.0f, refMs = 0.0f, refRun = 0.0f; int warm = 0;
        float lowMs = 0.0f, lowRun = 0.0f;           // low band peak now / before the event
        Ring lowHist;                                 // slow low-band peak, 3 ms back
        bool inRun = false; int runLen = 0; float runPeak = 0.0f; bool longRun = false;
        int pendWait = 0, pendAgo = 0, pendLen = 0; float pendGain = 1.0f, pendLowRef = 0.0f, pendPeak = 0.0f;   // click awaiting confirmation
    };

    float firLow (DeclickChannel&, float x) noexcept;
    void declick (float* const* ch, int nch, int n, const TransientParams& p, bool active) noexcept;
    void detect (DeclickChannel&, int pos, float hp, float lp, float k, float amount) noexcept;
    void writeClickGain (DeclickChannel&, int pos, int endAgo, int len, float g) const noexcept;

    double sr = 48000.0;
    int firLen = 127, firDelay = 63, look = 168, ramp = 24, maxRun = 144, confirmWait = 120, latency = 0;
    std::vector<float> fir;
    std::array<DeclickChannel, 2> dc;
    float decayLowPeak = 0, decayFast = 0, refCoef = 0;
    std::atomic<int> clickCount { 0 };
};

} // namespace clarity
