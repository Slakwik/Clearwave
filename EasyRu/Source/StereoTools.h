#pragma once
// Utility-style stereo tools + Mid/Side EQ, everything linear phase.
//  Mid and side each run through one partitioned FIR pass with two outputs:
//    low  = EQ(f) * LP(f)         (below the bass-mono frequency)
//    high = EQ(f) * (1 - LP(f))   (above)
//  so EQ, bass mono, width and audition cost one convolution per channel and keep mid and
//  side perfectly time aligned. Latency is constant (FIR centre + partition).
//  Width (1.0.4) changes only the diffuse part of the side signal (AmbienceSide), so panned sources keep their place.
//  LIVE scales the whole side signal: the analysis needs ~43 ms, which only the linear-phase path has.
//  LIVE: one minimum-phase FIR per channel with the same magnitude (bass mono, width, audition
//  and the M/S EQ + air band folded into it), short partitions -> about 1.3 ms of latency.

#include "AmbienceSide.h"
#include "Crossover.h"
#include "DelayLine.h"
#include <array>
#include <vector>

namespace clarity
{

struct MsEq
{
    // 3 bands per channel, each switchable: high pass - bell - low pass (cuts 24 dB/oct)
    bool  hpOn = false, bellOn = false, lpOn = false;
    float lowCut = 80.0f;
    float bellFreq = 1000.0f, bellGain = 0.0f, bellQ = 0.7f;
    float highCut = 12000.0f;
    double magnitude (double hz) const noexcept;   // linear, zero phase
    bool operator== (const MsEq& o) const noexcept;
};

struct StereoParams
{
    float monoHz = 120.0f; int slope = 4; float monoAmt = 0.0f;
    float width = 1.0f; bool monoAll = false, audition = false; float balance = 0.0f;
    float midDb = 0.0f, sideDb = 0.0f;
    MsEq mid, side;
    // Maag-style air band (boost-only analog shelf, also above 20 kHz), applied to mid and side
    float airDb = 0.0f, airHz = 20000.0f;
    static double airMagnitude (double hz, double f0, double gainDb) noexcept;
};

class StereoTools
{
public:
    void prepare (double sampleRate, int maxBlock, int firLength, int firBlock, bool live = false);
    int  getLatency() const noexcept { return liveMode ? mFir.getLatency() : firLen / 2 + mFir.getLatency(); }
    // apply = false: pure delay (bypass / delta)
    void process (float* L, float* R, int n, const StereoParams& p, bool apply);

private:
    void redesign (const StereoParams& p);
    bool redesignLive (const StereoParams& p);   // false while the previous IR change still crossfades
    void processLive (float* L, float* R, int n, const StereoParams& p, bool apply);
    void updateAmbienceTone (const StereoParams& p);
    static void design (std::vector<float>& h, double sr, int N, const MsEq& eq, const StereoParams& p, bool low);

    double sr = 48000.0;
    int firLen = 4096;
    bool liveMode = false;
    PartitionedFir mFir, sFir;
    std::vector<std::vector<float>> irs;
    StereoParams designed; bool hasDesign = false;
    int blocksSinceDesign = 1000;
    std::vector<float> M, S, dL, dR;
    DelayLine delay;
    AmbienceSide ambience;
    float stAmb = 0;
    float stLo = 1, stHi = 1, stM = 1, stS = 1, stBl = 1, stBr = 1;
};

} // namespace clarity
