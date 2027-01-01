#include "Shaper.h"
#include <cmath>

namespace clarity
{

static constexpr float kMaxLookMs = 5.0f;

//============================================================================== curves (threshold 1)
float ShaperStage::curve (Curve c, float x) noexcept
{
    switch (c)
    {
        case Curve::Linear:   return x;
        case Curve::HardClip: return std::clamp (x, -1.0f, 1.0f);
        case Curve::Tanh:     return std::tanh (x);
        case Curve::SineFold: return std::sin (1.5707963f * x);
        case Curve::TriFold:
        {
            float u = std::fmod (x + 1.0f, 4.0f); if (u < 0) u += 4.0f;
            return 1.0f - std::abs (u - 2.0f);
        }
        case Curve::SoftClip:
        default:
        {
            const float a = std::abs (x);
            return a <= 1.5f ? x - (4.0f / 27.0f) * x * x * x : (x > 0 ? 1.0f : -1.0f);
        }
    }
}

//============================================================================== ADAA2 math (double precision)
// F1, F2: first and second antiderivative of the normalised curve (F1(0) = F2(0) = 0).
// R1, R2: the same for the nonlinear residual r(x) = f(x) - x, which is what ADAA2 is applied to.
namespace adaa
{
constexpr double kLn2 = 0.69314718055994530942, kPi2Over12 = 0.82246703342411321824;

// Dilogarithm Li2(z) for z in [-1, 0]: power series, Landen's identity for z < -1/2
// (maps to w = z / (z - 1) in (1/3, 1/2], so the series always converges at least like 2^-k)
double li2Negative (double z) noexcept
{
    auto series = [] (double w)
    {
        double sum = 0.0, p = w;
        for (int k = 1; k < 200; ++k)
        {
            const double term = p / ((double) k * (double) k);
            sum += term;
            if (std::abs (term) < 1e-17 * std::abs (sum)) break;
            p *= w;
        }
        return sum;
    };
    if (z >= -0.5) return series (z);
    const double l = std::log1p (-z);
    return -series (z / (z - 1.0)) - 0.5 * l * l;
}

double F1 (Curve c, double x) noexcept
{
    const double a = std::abs (x);
    switch (c)
    {
        case Curve::Linear:   return 0.5 * x * x;
        case Curve::HardClip: return a <= 1.0 ? 0.5 * x * x : a - 0.5;
        case Curve::Tanh:     return a + std::log1p (std::exp (-2.0 * a)) - kLn2;
        case Curve::SineFold: return 0.63661977236758134308 * (1.0 - std::cos (1.57079632679489661923 * x));
        case Curve::TriFold:
        {
            double u = std::fmod (x + 1.0, 4.0); if (u < 0) u += 4.0;
            return (u <= 2.0 ? 0.5 * u * u - u : 3.0 * (u - 2.0) - 0.5 * (u * u - 4.0)) + 0.5;
        }
        case Curve::SoftClip:
        default:              return a <= 1.5 ? 0.5 * x * x - x * x * x * x / 27.0 : 0.9375 + (a - 1.5);
    }
}

double F2 (Curve c, double x) noexcept
{
    const double a = std::abs (x), sg = x < 0.0 ? -1.0 : 1.0;
    switch (c)
    {
        case Curve::Linear:   return x * x * x / 6.0;
        case Curve::HardClip: return a <= 1.0 ? x * x * x / 6.0 : sg * (1.0 / 6.0 + 0.5 * (a * a - 1.0) - 0.5 * (a - 1.0));
        case Curve::Tanh:     // integral of log(cosh t): a^2/2 - a ln2 + (Li2(-e^-2a) + pi^2/12) / 2
            return sg * (0.5 * a * a - a * kLn2 + 0.5 * (li2Negative (-std::exp (-2.0 * a)) + kPi2Over12));
        case Curve::SineFold: return 0.63661977236758134308 * (x - 0.63661977236758134308 * std::sin (1.57079632679489661923 * x));
        case Curve::TriFold:
        {
            // F1 is 4-periodic with mean 1/2: F2 = k * P + H(u) - H(1), x = 0 <-> u = 1
            auto H = [] (double u)
            {
                if (u <= 2.0) return u * u * u / 6.0 - 0.5 * u * u + 0.5 * u;
                const double d = u - 2.0;
                return 1.0 / 3.0 + 1.5 * d * d - (u * u * u / 6.0 - 2.0 * u - (8.0 / 6.0 - 4.0)) + 0.5 * d;
            };
            const double k = std::floor ((x + 1.0) / 4.0), u = x + 1.0 - 4.0 * k;
            return 2.0 * k + H (u) - 1.0 / 6.0;
        }
        case Curve::SoftClip:
        default:
        {
            if (a <= 1.5) return x * x * x / 6.0 - x * x * x * x * x / 135.0;
            const double d = a - 1.5;
            return sg * (0.50625 + 0.9375 * d + 0.5 * d * d);
        }
    }
}

static inline double R1 (Curve c, double x) noexcept { return F1 (c, x) - 0.5 * x * x; }
static inline double R2 (Curve c, double x) noexcept { return F2 (c, x) - x * x * x / 6.0; }
} // namespace adaa

struct Thr { float pos, neg, bias, off; };
static inline Thr thresholds (const ShapeBand& b) noexcept
{
    const float c = std::pow (10.0f, b.ceilDb / 20.0f);
    Thr t { c, c, 0.0f, 0.0f };
    if (b.asym)
    {
        // bias shifts the operating point (strong even harmonics), plus a slightly softer negative side
        t.neg  = c * (1.0f - 0.3f * b.asymAmt);
        t.bias = 0.6f * b.asymAmt * c;
    }
    return t;
}
static inline float shapeC (Curve cv, float v, const Thr& t) noexcept
{
    const float c = v >= 0.0f ? t.pos : t.neg;
    return c * ShaperStage::curve (cv, v / c);
}
// Residual r_c(v) = c * r(v / c) and its antiderivatives c^2 R1(v / c), c^3 R2(v / c); the ceiling c
// depends on the sign (asym), every branch is 0 with zero slope at v = 0, so the pieces join smoothly.
static inline double residualC (Curve cv, double v, const Thr& t) noexcept
{
    const double c = v >= 0.0 ? t.pos : t.neg;
    return c * (double) ShaperStage::curve (cv, (float) (v / c)) - v;
}
static inline double resR1C (Curve cv, double v, const Thr& t) noexcept
{
    const double c = v >= 0.0 ? t.pos : t.neg;
    return c * c * adaa::R1 (cv, v / c);
}
static inline double resR2C (Curve cv, double v, const Thr& t) noexcept
{
    const double c = v >= 0.0 ? t.pos : t.neg;
    return c * c * c * adaa::R2 (cv, v / c);
}

float ShaperStage::transfer (float x, const ShapeBand& b) noexcept
{
    const float g = std::pow (10.0f, b.driveDb / 20.0f);
    const Thr t = thresholds (b);
    const float v = x * g;
    float y = shapeC (b.curve, v + t.bias, t) - shapeC (b.curve, t.bias, t);
    // static view of the harmonic generators at full-scale envelope
    const float u = std::clamp (v, -1.0f, 1.0f);
    y += b.h2 * 0.5f * (u * u) - b.h3 * 0.5f * (4.0f * u * u * u - 3.0f * u);
    y = x + b.mix * (y - x);
    return y * std::pow (10.0f, b.outDb / 20.0f);
}

//==============================================================================
void ShaperStage::Limiter::prepare (int maxWin, int nch, double rate)
{
    maxW = std::max (1, maxWin);
    sig.assign ((size_t) std::max (1, nch), std::vector<float> ((size_t) maxW + 1, 0.0f));
    post.assign ((size_t) std::max (1, nch), std::vector<float> ((size_t) maxW + 1, 0.0f));
    gHist.assign ((size_t) maxW + 1, 1.0f); mHist.assign ((size_t) maxW + 1, 1.0f);
    dqIdx.assign ((size_t) maxW + 2, 0); dqVal.assign ((size_t) maxW + 2, 1.0f);
    rel = (float) std::exp (-1.0 / (0.060 * rate));
    envRel = (float) std::exp (-1.0 / (0.005 * rate));
    reset();
}
void ShaperStage::Limiter::reset()
{
    for (auto& v : sig) std::fill (v.begin(), v.end(), 0.0f);
    for (auto& v : post) std::fill (v.begin(), v.end(), 0.0f);
    std::fill (mHist.begin(), mHist.end(), 1.0f);
    dqHead = dqTail = 0; boxSum = (double) W; g = 1.0f; pos = 0; t = 0;
}

void ShaperStage::prepare (double sampleRate, int maxBlock, int numChannels, int firLength, int firBlock, bool live)
{
    sr = sampleRate; numCh = std::max (1, numChannels); maxBlk = std::max (16, maxBlock);
    split.prepare (sr, numCh, 2, live ? 0 : firLength, firBlock);
    // LIVE (1.5.0): a 2x lane with a polyphase IIR half-band (a few samples of latency) instead of none
    activeLanes = live ? 2 : numLanes;
    const auto osType = live ? juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR
                             : juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple;
    osMax = 0;
    for (int i = 0; i < activeLanes; ++i)
    {
        auto& L = lanes[(size_t) i];
        L.rate = sr * (1 << i);
        L.latency = 0;
        for (auto& o : L.os)
        {
            o.reset();
            if (i > 0)
            {
                o = std::make_unique<juce::dsp::Oversampling<float>> ((size_t) numCh, (size_t) i, osType, true, true);
                o->initProcessing ((size_t) maxBlk);
                L.latency = (int) std::lround (o->getLatencyInSamples());
            }
        }
        const int maxW = live ? 1 : (1 << i) * (int) std::ceil (kMaxLookMs * 0.001 * sr);   // whole base-rate samples
        L.lim.prepare (maxW, numCh, L.rate);
        // look-ahead latency (maxW at the lane rate) expressed at the base rate
        L.latency += maxW >> i;
        // ADAA2 delays every band by one lane sample; the align line adds 2^i - 1 more = one base sample
        L.align.prepare (numCh, (1 << i) - 1);
        L.latency += 1;
        osMax = std::max (osMax, L.latency);
    }
    for (int i = activeLanes; i < numLanes; ++i)   // LIVE: free the unused oversampling lanes
        for (auto& o : lanes[(size_t) i].os) o.reset();
    for (int i = 0; i < activeLanes; ++i)
    {
        // the look-ahead delay is maxW/factor base samples; round so every lane totals osMax
        auto& L = lanes[(size_t) i];
        L.pad.prepare (numCh, osMax - L.latency);
    }
    for (auto& b : bandBuf) b.assign ((size_t) numCh, std::vector<float> ((size_t) maxBlk, 0.0f));
    bypassDly.assign ((size_t) numCh, std::vector<float> ((size_t) std::max (1, getLatency()), 0.0f));
    scratch.assign ((size_t) maxBlk * 8, 0.0f);
    for (auto& b : bst) for (auto& s : b) s = BandState {};
    const size_t laneMax = (size_t) maxBlk << (activeLanes - 1);
    for (int b = 0; b < 3; ++b)
    {
        hubDry[(size_t) b].assign ((size_t) numCh, std::vector<float> (laneMax, 0.0f));
        hubMirror[(size_t) b].assign ((size_t) numCh, std::vector<float> (laneMax, 0.0f));
        hub[(size_t) b].inPrev = {}; hub[(size_t) b].maskPrev = 0.0f;
        hub[(size_t) b].crestPeak = hub[(size_t) b].crestRms = 0.0;
        auto& h = hub[(size_t) b];
        h.mirror = {}; h.dryPrev = {}; h.tc.reset(); h.detRate = 0.0;
        dynMeter[(size_t) b].store (0.0f);
    }
    hubTmp.assign (laneMax, 0.0f); hubMask.assign (laneMax, 0.0f);
    dpos = 0; wet = 0.0f;
}

void ShaperStage::process (float* const* ch, int numChannels, int numSamples, const ShaperParams& p, int lane)
{
    const int nc = std::min (numChannels, numCh);
    if (nc <= 0) return;
    BandSplitter::Config cfg;
    cfg.mode = p.filter.mode; cfg.mixHz = p.filter.mixHz; cfg.slope = p.filter.slope;
    cfg.hz[0] = p.xoverHz[0]; cfg.hz[1] = p.xoverHz[1];
    split.setConfig (cfg);
    lane = std::clamp (lane, 0, activeLanes - 1);
    for (int off = 0; off < numSamples; off += maxBlk)
        processChunk (ch, nc, off, std::min (maxBlk, numSamples - off), p, lane);
}

void ShaperStage::shapeBand (float* x, int n, BandState& st, const ShapeBand& b, bool on, double rate) noexcept
{
    // Off: the same one-sample delay as a shaped band, so all bands stay time aligned
    if (! on)
    {
        for (int i = 0; i < n; ++i) { const float s = x[i]; x[i] = st.sPrev; st.sPrev = s; }
        st.primed = false;
        st.env = st.dcX = st.dcY = 0.0f;
        return;
    }

    const float g = std::pow (10.0f, b.driveDb / 20.0f);
    const float og = std::pow (10.0f, b.outDb / 20.0f);
    const Thr t = thresholds (b);
    const float off = shapeC (b.curve, t.bias, t);
    const float atk = std::exp (-1.0f / (0.0005f * (float) rate)), rls = std::exp (-1.0f / (0.030f * (float) rate));
    const float dcA = std::exp (-2.0f * 3.14159265f * 5.0f / (float) rate);   // 5 Hz, on the difference only
    const bool harm = b.h2 > 0.001f || b.h3 > 0.001f;
    const bool nonlinear = b.curve != Curve::Linear;
    const double eps = 1e-4 * std::min (t.pos, t.neg);   // ill-conditioning threshold in the v domain

    if (! st.primed)
    {
        // (re)start the ADAA history from the previous input, so the delay stays exact
        const double v = (double) st.sPrev * g + t.bias;
        st.x1 = st.x2 = v;
        st.r2x1 = nonlinear ? resR2C (b.curve, v, t) : 0.0;
        st.d12 = nonlinear ? resR1C (b.curve, v, t) : 0.0;
        st.primed = true;
    }

    for (int i = 0; i < n; ++i)
    {
        const float s = x[i];
        const double x0 = (double) s * g + t.bias;

        // second-order ADAA of the residual; its output belongs to x1 (one sample back)
        double res = 0.0;
        if (nonlinear)
        {
            const double r2x0 = resR2C (b.curve, x0, t);
            const double d01 = std::abs (x0 - st.x1) > eps ? (r2x0 - st.r2x1) / (x0 - st.x1)
                                                            : resR1C (b.curve, 0.5 * (x0 + st.x1), t);
            if (std::abs (x0 - st.x2) > eps)
                res = 2.0 * (d01 - st.d12) / (x0 - st.x2);
            else
            {
                const double xb = 0.5 * (x0 + st.x2), delta = xb - st.x1;
                res = std::abs (delta) > eps
                    ? 2.0 / delta * (resR1C (b.curve, xb, t) + (st.r2x1 - resR2C (b.curve, xb, t)) / delta)
                    : residualC (b.curve, 0.5 * (xb + st.x1), t);
            }
            st.r2x1 = r2x0;
            st.d12 = d01;
        }
        float y = (float) (st.x1 + res) - off;
        const float sd = st.sPrev;                 // dry sample aligned with y
        st.x2 = st.x1;
        st.x1 = x0;
        st.sPrev = s;

        if (harm)
        {
            const float v0 = sd * g;
            const float a = std::abs (v0);
            st.env = a + (a > st.env ? atk : rls) * (st.env - a);
            const float e = st.env + 1e-9f;
            const float u = std::clamp (v0 / e, -1.0f, 1.0f);
            y += b.h2 * 0.5f * e * (2.0f * u * u - 1.0f) - b.h3 * 0.5f * e * (4.0f * u * u * u - 3.0f * u);
        }
        // DC removal on the generated difference only (original band untouched)
        const float diff = y - sd;
        const float hp = diff - st.dcX + dcA * st.dcY;
        st.dcX = diff; st.dcY = hp;
        x[i] = (sd + b.mix * hp) * og;
    }
}

void ShaperStage::hubBand (int band, float* const* x, int nc, int n, const ShapeBand& b, bool enabled, double rate) noexcept
{
    auto& h = hub[(size_t) band];
    auto& dry = hubDry[(size_t) band];
    auto& mir = hubMirror[(size_t) band];

    // dry band, delayed by the same one lane sample as the shaper output
    for (int c = 0; c < nc; ++c)
    {
        float* d = dry[(size_t) c].data();
        float prev = h.dryPrev[(size_t) c];
        for (int i = 0; i < n; ++i) { d[i] = prev; prev = x[c][i]; }
        h.dryPrev[(size_t) c] = prev;
    }

    // transient / sustain analysis of the dry band (linked): mask 0 (sustain) .. 1 (transient) for the matrix,
    // plus the per-band attack / sustain shaping in front of the dynamics. mask[i] is aligned with output sample i.
    float* mask = hubMask.data();
    if (h.tc.rate() != rate) h.tc.prepare (rate);
    const bool shapeTr = enabled && b.shapesTransients();
    for (int i = 0; i < n; ++i)
    {
        mask[i] = h.maskPrev;
        float e = std::abs (x[0][i]);
        if (nc > 1) e = std::max (e, std::abs (x[1][i]));
        h.tc.feed (e);
        h.maskPrev = h.tc.mask();
        const float g = h.tc.gain (shapeTr ? b.trAttack : 0.0f, shapeTr ? b.trSustain : 0.0f);
        if (g != 1.0f) for (int c = 0; c < nc; ++c) x[c][i] *= g;
    }

    // dynamics (mmCompressor core), linked, in front of the saturation
    if (enabled && b.dynOn)
    {
        const auto model = (mmc::CompressorType) std::clamp (b.dynModel, 0, mmc::kNumTypes - 1);
        if (h.detRate != rate) { h.det.prepare (rate); h.detRate = rate; }
        // Auto attack / auto release (1.5.1). Crest-factor law from the literature (Giannoulis, Massberg & Reiss,
        // "Parameter Automation in a Dynamic Range Compressor", JAES 2013; same law as CTAGDRC):
        //   CF^2 = peak^2 / rms^2 (peak and RMS with 200 ms), attack = 2 * 80 ms / CF^2, release = 2 * 1 s / CF^2 - attack.
        // Transient material (high crest factor) -> short times, dense material -> long times. Averaged per block.
        float attMs = b.dynAttMs, fastRelMs = 0.0f;
        if (b.dynAutoAtt || b.dynAutoRel)
        {
            const double a1 = std::exp (-1.0 / (rate * 0.2)), b1 = 1.0 - a1;
            double sumA = 0.0, sumR = 0.0;
            for (int i = 0; i < n; ++i)
            {
                double e = std::abs ((double) x[0][i]);
                if (nc > 1) e = std::max (e, std::abs ((double) x[1][i]));
                const double sq = e * e;
                h.crestPeak = std::max (sq, a1 * h.crestPeak + b1 * sq);
                h.crestRms = a1 * h.crestRms + b1 * sq;
                const double cf2 = h.crestRms > 1e-12 ? std::max (1.0, h.crestPeak / h.crestRms) : 1.0;
                const double ta = 2.0 * 0.080 / cf2, tr = 2.0 * 1.0 / cf2 - ta;
                sumA += ta; sumR += tr;
            }
            if (b.dynAutoAtt) attMs = (float) std::clamp (1000.0 * sumA / n, 0.1, 80.0);
            if (b.dynAutoRel) fastRelMs = (float) std::clamp (1000.0 * sumR / n, 20.0, 1000.0);
        }
        h.det.configure (model, attMs, b.dynRelMs, b.dynAutoRel, fastRelMs);
        mmc::gain::CurveParams cp;
        cp.thresholdDb = b.dynThrDb;
        cp.ratio = b.dynRatio;
        cp.kneeDb = mmc::models::effectiveKneeDb (model, 6.0f);
        cp.upwardFloorDb = b.dynFloorDb;
        cp.direction = (mmc::Direction) std::clamp (b.dynDir, 0, 2);
        cp.upwardRatio = b.dynDir == 2 ? b.dynUpRatio : 0.0f;   // DUAL: own upward ratio, UP: uses RATIO
        float extreme = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            float e = std::abs (x[0][i]);
            if (nc > 1) e = std::max (e, std::abs (x[1][i]));
            const float envDb = h.det.process (e, 0.3f);
            float gDb = mmc::gain::computeGainDb (envDb, cp);
            if (cp.direction != mmc::Direction::Down)
            {   // 1.5.2 upward floor: full lift at/above the floor, none 12 dB below it (silence and noise stay down)
                const float down = cp.direction == mmc::Direction::Dual
                                 ? mmc::gain::downwardGainDb (envDb, cp.thresholdDb, cp.ratio, cp.kneeDb) : 0.0f;
                const float fade = std::clamp ((envDb - cp.upwardFloorDb) / 12.0f + 1.0f, 0.0f, 1.0f);
                gDb = down + (gDb - down) * fade;
            }
            if (std::abs (gDb) > std::abs (extreme)) extreme = gDb;
            const float g = mmc::dbToLin (gDb);
            for (int c = 0; c < nc; ++c) x[c][i] *= g;
        }
        if (std::abs (extreme) > std::abs (dynMeter[(size_t) band].load (std::memory_order_relaxed)))
            dynMeter[(size_t) band].store (extreme);
    }
    else if (h.detRate != 0.0)
    {
        h.det.reset();
        h.detRate = 0.0;
    }

    // saturation with an optional harmonic filter. A twin shaper fed with -u gives r(-u):
    //   y+ = ud + r(u), y- = -ud + r(-u)   (ud = shaper input one sample back)
    //   even only -> ud + (r(u) + r(-u)) / 2 = ud + (y+ + y-) / 2
    //   (odd only is simply the symmetric curve, both the asymmetric one: no twin needed)
    const bool sat = enabled && b.on;
    ShapeBand sb = b;
    sb.outDb = 0.0f;
    const bool twin = sat && b.harm == 1;   // even only: keep the even part of the asymmetric curve
    for (int c = 0; c < nc; ++c)
    {
        float* xc = x[c];
        const float uLast = xc[n - 1];
        if (twin)
        {
            float* tw = mir[(size_t) c].data();
            float* ud = hubTmp.data();
            float prev = h.inPrev[(size_t) c];
            for (int i = 0; i < n; ++i) { ud[i] = prev; prev = xc[i]; tw[i] = -xc[i]; }
            shapeBand (xc, n, bst[(size_t) band][(size_t) c], sb, true, rate);    // y+
            shapeBand (tw, n, h.mirror[(size_t) c], sb, true, rate);              // y-
            for (int i = 0; i < n; ++i) xc[i] = ud[i] + 0.5f * (xc[i] + tw[i]);
        }
        else
        {
            shapeBand (xc, n, bst[(size_t) band][(size_t) c], sb, sat, rate);
            h.mirror[(size_t) c].primed = false;
            h.mirror[(size_t) c].sPrev = -uLast;
        }
        h.inPrev[(size_t) c] = uLast;
    }

    // band output gain and the matrix weighting of the delta (processed - dry)
    const float og = std::pow (10.0f, b.outDb / 20.0f);
    const float wM = std::min (1.0f, 1.0f + b.msBias), wS = std::min (1.0f, 1.0f - b.msBias);
    const float wT = std::min (1.0f, 1.0f + b.tsBias), wU = std::min (1.0f, 1.0f - b.tsBias);
    const bool msNeutral = std::abs (b.msBias) < 1e-4f, tsNeutral = std::abs (b.tsBias) < 1e-4f;
    for (int i = 0; i < n; ++i)
    {
        const float w = tsNeutral ? 1.0f : wT * mask[i] + wU * (1.0f - mask[i]);
        if (nc > 1 && ! msNeutral)
        {
            const float dL = x[0][i] * og - dry[0][(size_t) i], dR = x[1][i] * og - dry[1][(size_t) i];
            const float dM = 0.5f * (dL + dR) * wM * w, dS = 0.5f * (dL - dR) * wS * w;
            x[0][i] = dry[0][(size_t) i] + dM + dS;
            x[1][i] = dry[1][(size_t) i] + dM - dS;
        }
        else
            for (int c = 0; c < nc; ++c)
            {
                const float d0 = dry[(size_t) c][(size_t) i];
                x[c][i] = d0 + (x[c][i] * og - d0) * w;
            }
    }
}

void ShaperStage::outputStage (float* const* ch, int nc, int n, Limiter& lim, const ShaperParams& p, double rate) noexcept
{
    const float c = std::pow (10.0f, p.clipDb / 20.0f);
    const int W = std::clamp ((int) std::lround (p.lookMs * 0.001 * rate), 0, lim.maxW);
    const bool look = W > 0;
    if (look && W != lim.W) { lim.W = W; lim.reset(); }
    const int M = lim.maxW + 1;
    const float k = 0.7f * c;

    for (int i = 0; i < n; ++i)
    {
        float gain = 1.0f;
        {   // rise-time analysis on a peak envelope: from half the ceiling up to the top of an over
            float a = 0.0f;
            for (int cc = 0; cc < nc; ++cc) a = std::max (a, std::abs (ch[cc][i]));
            const float env = std::max (a, lim.prevA * lim.envRel);
            if (lim.rise < 0) { if (env > 0.5f * c && lim.prevA <= 0.5f * c) { lim.rise = 0; lim.peakA = env; } }
            else if (env > lim.peakA) { lim.peakA = env; ++lim.rise; }
            else
            {
                if (lim.peakA > c && lim.rise > 0)
                {
                    // look-ahead a bit longer than the rise -> transient caught without distortion
                    const float ms = std::clamp (1.5f * (float) lim.rise / (float) rate * 1000.0f, 0.3f, kMaxLookMs);
                    suggestMs.store (suggestMs.load() * 0.9f + 0.1f * ms);
                }
                lim.rise = -1;
            }
            lim.prevA = env;
        }
        if (look)
        {
            float a = 0.0f;
            for (int cc = 0; cc < nc; ++cc) a = std::max (a, std::abs (ch[cc][i]));
            const float gt = a > c ? c / a : 1.0f;
            // sliding minimum over the last W samples (monotonic deque)
            const long long tt = lim.t;
            const int Q = (int) lim.dqIdx.size();
            while (lim.dqTail != lim.dqHead && lim.dqVal[(size_t) ((lim.dqTail - 1 + Q) % Q)] >= gt) lim.dqTail = (lim.dqTail - 1 + Q) % Q;
            lim.dqVal[(size_t) lim.dqTail] = gt; lim.dqIdx[(size_t) lim.dqTail] = (int) (tt % 1000000007LL);
            lim.dqTail = (lim.dqTail + 1) % Q;
            while (((int) (tt % 1000000007LL) - lim.dqIdx[(size_t) lim.dqHead] + 1000000007) % 1000000007 >= W) lim.dqHead = (lim.dqHead + 1) % Q;
            const float m = lim.dqVal[(size_t) lim.dqHead];
            // box average of the min-hold over W -> smooth gain that reaches gt exactly at the delayed peak
            const int hp = lim.pos;
            lim.boxSum += (double) m - (double) lim.mHist[(size_t) ((hp - W + M) % M)];
            lim.mHist[(size_t) hp] = m;
            const float s = (float) (lim.boxSum / (double) W);
            lim.g = s < lim.g ? s : s + lim.rel * (lim.g - s);
            gain = std::min (lim.g, s);
            ++lim.t;
        }
        for (int cc = 0; cc < nc; ++cc)
        {
            float x = ch[cc][i];
            if (look)
            {
                auto& sg = lim.sig[(size_t) cc];
                sg[(size_t) lim.pos] = x;
                x = sg[(size_t) ((lim.pos - (W - 1) + M) % M)] * gain;     // signal delayed by W-1
            }
            // clipper (catches what is left; true-peak safe at the oversampled rate)
            if (p.clipMode == 1) x = std::clamp (x, -c, c);
            else
            {
                const float a = std::abs (x);
                if (a > k) x = std::copysign (k + (c - k) * std::tanh ((a - k) / (c - k)), x);
            }
            // pad so the total look-ahead delay is always maxW (constant latency)
            auto& po = lim.post[(size_t) cc];
            const int padD = lim.maxW - (look ? W - 1 : 0);
            po[(size_t) lim.pos] = x;
            ch[cc][i] = po[(size_t) ((lim.pos - padD + M) % M)];
        }
        if (++lim.pos >= M) lim.pos = 0;
    }
}

void ShaperStage::processChunk (float* const* chPtr, int nc, int off, int n, const ShaperParams& p, int laneIdx)
{
    const float* in[2] = { chPtr[0] + off, nc > 1 ? chPtr[1] + off : nullptr };
    float* bp[3][2];
    for (int b = 0; b < 3; ++b) for (int c = 0; c < nc; ++c) bp[b][c] = bandBuf[(size_t) b][(size_t) c].data();
    float* const* bpp[3] = { bp[0], bp[1], bp[2] };
    split.process (in, nc, n, bpp);   // always running: warm state, no dropouts when switching

    // neutral path: pure delay of the full latency
    const int D = (int) bypassDly[0].size();
    for (int c = 0; c < nc; ++c)
    {
        auto& dl = bypassDly[(size_t) c];
        float* d = chPtr[c] + off;
        int dp = dpos;
        for (int i = 0; i < n; ++i) { float& s = dl[(size_t) dp]; const float o = s; s = d[i]; d[i] = o; if (++dp >= D) dp = 0; }
        if (c == nc - 1) dpos = dp;
    }

    const bool active = p.active();
    if (! active && wet <= 0.0f) return;   // output = delayed input

    auto& L = lanes[(size_t) laneIdx];
    // shaped path
    std::array<juce::dsp::AudioBlock<float>, 3> up;
    for (int b = 0; b < 3; ++b)
    {
        juce::dsp::AudioBlock<float> blk (bp[b], (size_t) nc, (size_t) n);
        up[(size_t) b] = L.os[0] ? L.os[(size_t) b]->processSamplesUp (blk) : blk;
    }
    const int un = (int) up[0].getNumSamples();
    for (int b = 0; b < 3; ++b)
    {
        const auto& sb = p.band[(size_t) b];
        if (sb.hubNeutral())   // 1.4 path, bit-exact
        {
            auto& h = hub[(size_t) b];   // keep the hub's history current for a click-free switch
            for (int c = 0; c < nc; ++c) h.dryPrev[(size_t) c] = h.inPrev[(size_t) c] = up[(size_t) b].getChannelPointer ((size_t) c)[un - 1];
            for (int c = 0; c < nc; ++c)
                shapeBand (up[(size_t) b].getChannelPointer ((size_t) c), un, bst[(size_t) b][(size_t) c], sb, sb.on && p.enabled, L.rate);
        }
        else
        {
            float* xp[2] = { up[(size_t) b].getChannelPointer (0), nc > 1 ? up[(size_t) b].getChannelPointer (1) : nullptr };
            hubBand (b, xp, nc, un, sb, p.enabled, L.rate);
        }
    }
    for (int c = 0; c < nc; ++c)
    {
        float* d0 = up[0].getChannelPointer ((size_t) c);
        const float* d1 = up[1].getChannelPointer ((size_t) c);
        const float* d2 = up[2].getChannelPointer ((size_t) c);
        for (int i = 0; i < un; ++i) d0[i] += d1[i] + d2[i];
    }
    float* upPtr[2] = { up[0].getChannelPointer (0), nc > 1 ? up[0].getChannelPointer (1) : nullptr };
    L.align.process (upPtr, nc, un);   // bands are one lane sample late; complete it to one base sample
    if (p.clipOn && p.enabled) outputStage (upPtr, nc, un, L.lim, p, L.rate);
    else
    {
        ShaperParams none = p; none.lookMs = 0.0f; none.clipDb = 200.0f;   // keep the constant look-ahead delay
        outputStage (upPtr, nc, un, L.lim, none, L.rate);
    }
    if (L.os[0])
    {
        juce::dsp::AudioBlock<float> outBlk (bp[0], (size_t) nc, (size_t) n);
        L.os[0]->processSamplesDown (outBlk);
    }
    L.pad.process (bp[0], nc, n);

    // crossfade neutral <-> active (20 ms)
    const float target = active ? 1.0f : 0.0f, step = 1.0f / (0.02f * (float) sr);
    float w = wet;
    for (int c = 0; c < nc; ++c)
    {
        w = wet;
        float* d = chPtr[c] + off;
        const float* s = bp[0][c];
        for (int i = 0; i < n; ++i)
        {
            w = target > w ? std::min (target, w + step) : std::max (target, w - step);
            d[i] += w * (s[i] - d[i]);
        }
    }
    wet = w;
}

} // namespace clarity
