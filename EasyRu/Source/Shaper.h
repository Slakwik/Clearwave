#pragma once
// Clarity-XL tri-band Shaper: waveshaper / saturator / clipper per band + output clipper.
//  Per band (individually switchable): curve, drive, ceiling, sym/asym, 2nd & 3rd harmonic
//  generators, mix, output.
//  Anti-aliasing: oversampled (linear-phase FIR half-band chain) PLUS second-order
//  antiderivative anti-aliasing (ADAA, Bilbao et al. 2017) on the *nonlinear residual* of every
//  curve: f(x) = x + r(x). The linear part is passed with the exact one-sample delay of ADAA2, so an
//  active band below its ceiling stays perfectly flat; only the generated harmonics (where aliasing
//  comes from) go through the ADAA low-pass. Every band path - shaped, linear or off - is delayed by
//  exactly one sample at the lane rate, and each lane pads this to one base-rate sample.
//  DC: whatever DC a band creates (asym, bias, even harmonics) is removed from the
//  *difference* signal only, so the original band is never phase-shifted by a DC filter.

#include "Crossover.h"
#include "DelayLine.h"
#include "MotionStage.h"   // FilterCfg
#include "mmc/Detector.h"
#include "mmc/GainComputer.h"
#include "TransientCore.h"
#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace clarity
{

enum class Curve { Linear = 0, SoftClip, HardClip, Tanh, SineFold, TriFold };

// Antiderivatives of the normalised curves for ADAA (double precision, F1(0) = F2(0) = 0)
namespace adaa
{
double F1 (Curve c, double x) noexcept;
double F2 (Curve c, double x) noexcept;
double li2Negative (double z) noexcept;   // dilogarithm for z in [-1, 0]
}

struct ShapeBand
{
    bool  on = false;
    Curve curve = Curve::SoftClip;
    float driveDb = 0.0f;    // 0..24
    float ceilDb = 0.0f;     // -24..0  (curve threshold)
    bool  asym = false;
    float asymAmt = 0.3f;    // 0..1
    float h2 = 0.0f;         // 0..1   2nd harmonic generator
    float h3 = 0.0f;         // 0..1   3rd harmonic generator
    float mix = 1.0f;
    float outDb = 0.0f;

    // 1.5 hub (MATRIX view). All neutral = exactly the 1.4 band.
    // Dynamics: the compressor core of mmCompressor, linked stereo, before the saturation.
    bool  dynOn = false;
    int   dynDir = 0;          // mmc::Direction: 0 down, 1 up, 2 dual
    int   dynModel = 0;        // mmc::CompressorType: Digital, VCA, FET, Opto, Tube, PWM
    float dynThrDb = -18.0f;
    float dynRatio = 2.0f;
    float dynFloorDb = -60.0f; // 1.5.2: upward floor - the lift fades out over 12 dB below it
    float dynUpRatio = 2.0f;   // 1.5.1: ratio of the upward branch in DUAL (down and up set separately)
    float dynAttMs = 10.0f;
    float dynRelMs = 120.0f;
    bool  dynAutoAtt = false;  // 1.5.1: attack follows the material (fast on sharp onsets, slow on sustained sounds)
    bool  dynAutoRel = false;  // 1.5.1: program dependent release
    // Harmonics (the single harmonics control, 1.5): 0 odd (symmetric curve), 1 even only, 2 both (asymmetric curve).
    // The processor derives 'asym' from it; only "even" needs the twin shaper.
    int   harm = 0;
    // Transient shaper per band (1.5, replaces the 1.4 full-band shaper): -1..1 each
    float trAttack = 0.0f, trSustain = 0.0f;
    // Matrix (Panomatrix style): only the band's delta (processed - dry) is weighted.
    float msBias = 0.0f;       // -1 side only .. 0 L/R .. +1 mid only
    float tsBias = 0.0f;       // -1 sustain only .. 0 full .. +1 transient only

    bool hubNeutral() const noexcept
    {
        return ! dynOn && harm != 1 && ! shapesTransients() && std::abs (msBias) < 1e-4f && std::abs (tsBias) < 1e-4f;
    }
    bool shapesTransients() const noexcept { return std::abs (trAttack) > 1e-4f || std::abs (trSustain) > 1e-4f; }
    bool processes() const noexcept { return on || dynOn || shapesTransients(); }
};

struct ShaperParams
{
    std::array<ShapeBand, 3> band {};
    std::array<float, 2> xoverHz { 150.0f, 2500.0f };
    FilterCfg filter;
    bool  clipOn = false;
    int   clipMode = 0;      // 0 soft, 1 hard
    float clipDb = -0.3f;
    float lookMs = 0.0f;     // default off; 0 = pure clipper, >0 = look-ahead clip-limiter in front of the clipper
    bool  enabled = true;

    bool active() const noexcept
    {
        if (! enabled) return false;
        if (clipOn) return true;
        for (auto& b : band) if (b.processes()) return true;
        return false;
    }
};

class ShaperStage
{
public:
    static constexpr int numLanes = 4;   // 1x 2x 4x 8x
    // live: IIR band split, one 2x lane with a polyphase IIR half-band, no output look-ahead
    void prepare (double sampleRate, int maxBlock, int numChannels, int firLength, int firBlock, bool live = false);
    int  getLatency() const noexcept { return split.getLatency() + osMax; }
    void process (float* const* ch, int numChannels, int numSamples, const ShaperParams& p, int lane);

    // static transfer of one band (normalised input, used by the GUI)
    static float transfer (float x, const ShapeBand& b) noexcept;
    // look-ahead suggestion (ms) from the measured rise time of peaks hitting the ceiling
    float getSuggestedLookMs() const noexcept { return suggestMs.load(); }
    // MATRIX view meters: deepest dynamics gain change (dB, < 0 cut, > 0 boost) since the last call
    float takeDynDb (int band) noexcept { return dynMeter[(size_t) band].exchange (0.0f); }
    static float curve (Curve c, float x) noexcept;

private:
    struct BandState
    {
        double x1 = 0, x2 = 0;      // ADAA2 history (drive + bias applied)
        double r2x1 = 0, d12 = 0;   // R2(x1) and the first divided difference D(x1, x2)
        bool primed = false;        // history valid (false after the band was off)
        float sPrev = 0;            // input one sample back (the delayed dry/linear path)
        float env = 0, dcX = 0, dcY = 0;
    };
    struct Limiter   // linked look-ahead gain (min-hold + box average), constant latency = maxW
    {
        int maxW = 1, W = 1, pos = 0;
        std::vector<std::vector<float>> sig, post;   // [ch][maxW+1]
        std::vector<float> gHist, mHist;              // gain history / min-hold history (box)
        std::vector<int> dqIdx; std::vector<float> dqVal; int dqHead = 0, dqTail = 0;
        double boxSum = 0.0; float g = 1.0f, rel = 0.999f;
        long long t = 0;
        int rise = -1; float prevA = 0.0f, peakA = 0.0f, envRel = 0.99f;   // transient rise-time analysis
        void prepare (int maxWin, int nch, double rate);
        void reset();
    };
    struct Lane
    {
        std::array<std::unique_ptr<juce::dsp::Oversampling<float>>, 3> os;
        DelayLine pad;
        DelayLine align;   // (2^lane - 1) lane samples: ADAA2's one lane sample + this = one base sample
        Limiter lim;
        int latency = 0;
        double rate = 48000.0;
    };
    void outputStage (float* const* ch, int nc, int n, Limiter& lim, const ShaperParams& p, double rate) noexcept;
    void processChunk (float* const* ch, int nc, int off, int n, const ShaperParams& p, int lane);
    void shapeBand (float* x, int n, BandState& st, const ShapeBand& b, bool on, double rate) noexcept;
    // 1.5 hub path of one band (stereo at the lane rate): dynamics -> saturation (harmonic filter)
    // -> matrix weighting of the delta. Same one-lane-sample delay as shapeBand.
    void hubBand (int band, float* const* x, int nc, int n, const ShapeBand& b, bool enabled, double rate) noexcept;
    struct HubState
    {
        mmc::LevelDetector det;
        double detRate = 0.0;
        std::array<BandState, 2> mirror {};   // shaper state of the negated input (odd / even split)
        std::array<float, 2> dryPrev {};      // one-sample delay of the dry band
        std::array<float, 2> inPrev {};       // one-sample delay of the shaper input (after the dynamics)
        float maskPrev = 0.0f;
        double crestPeak = 0.0, crestRms = 0.0;   // crest-factor detector for auto attack / release (1.5.1)
        TransientCore tc;                     // transient / sustain analysis + attack / sustain gain (linked)
    };
    std::array<HubState, 3> hub {};
    std::array<std::vector<std::vector<float>>, 3> hubDry, hubMirror;   // [band][ch][lane samples]
    std::vector<float> hubTmp, hubMask;
    std::array<std::atomic<float>, 3> dynMeter {};
    BandSplitter split;
    std::array<Lane, numLanes> lanes;
    int osMax = 0, maxBlk = 512, numCh = 2;
    int activeLanes = numLanes;   // 1 in LIVE
    double sr = 48000.0;
    std::array<std::vector<std::vector<float>>, 3> bandBuf;
    std::array<std::array<BandState, 2>, 3> bst {};
    std::vector<std::vector<float>> bypassDly;
    std::vector<float> scratch;
    int dpos = 0;
    float wet = 0.0f;
    std::atomic<float> suggestMs { 1.0f };
};

} // namespace clarity
