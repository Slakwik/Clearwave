#include "Crossover.h"
#include "SimdMath.h"
#include <algorithm>
#include <cmath>

namespace clarity
{

//==============================================================================
void PartitionedFir::prepare (int irLength, int blockSize, int numChannels)
{
    B = juce::nextPowerOfTwo (std::max (16, blockSize));
    N = std::max (B, irLength);
    P = (N + B - 1) / B;
    int order = 0; while ((1 << order) < 2 * B) ++order;
    fft = std::make_unique<RealFft> (order);
    const auto nb = (size_t) B + 1;
    for (auto& g : H)
        for (auto& ir : g) { ir.resize ((size_t) P); for (auto& sp : ir) sp.assign (nb); }
    slotIRs = { 0, 0 }; gen = 0; numIRs = 0;
    chans.assign ((size_t) std::max (1, numChannels), Chan {});
    for (auto& c : chans)
    {
        c.in.assign ((size_t) (2 * B), 0.0f);
        c.work.assign ((size_t) (2 * B), 0.0f);
        c.fdl.resize ((size_t) P); for (auto& sp : c.fdl) sp.assign (nb);
        for (auto& o : c.out) o.assign ((size_t) B, 0.0f);
    }
    acc.assign (nb); acc2.assign (nb);
    tmp.assign ((size_t) (2 * B), 0.0f);
}

void PartitionedFir::reset()
{
    for (auto& c : chans)
    {
        std::fill (c.in.begin(), c.in.end(), 0.0f);
        for (auto& f : c.fdl) f.clear();
        for (auto& o : c.out) std::fill (o.begin(), o.end(), 0.0f);
        c.fill = 0; c.pos = 0; c.gen = gen;
    }
}

void PartitionedFir::spectra (const std::vector<float>& ir, std::vector<Spec>& dst)
{
    for (int p = 0; p < P; ++p)
    {
        std::fill (tmp.begin(), tmp.end(), 0.0f);
        for (int i = 0; i < B; ++i)
        {
            const int k = p * B + i;
            tmp[(size_t) i] = k < (int) ir.size() ? ir[(size_t) k] : 0.0f;
        }
        fft->forward (tmp.data(), dst[(size_t) p].re.data(), dst[(size_t) p].im.data());
    }
}

bool PartitionedFir::setIRs (const std::vector<std::vector<float>>& irs)
{
    // while a change is still pending (not yet picked up by the audio blocks) just replace it;
    // the slot the channels are still reading from is never touched
    bool pending = false;
    for (auto& c : chans) pending = pending || c.gen != gen;
    const int slot = pending ? (gen & 1) : ((gen + 1) & 1);
    const int n = std::min ((int) irs.size(), maxIRs);
    for (int j = 0; j < maxIRs; ++j)
    {
        if (j < n) spectra (irs[(size_t) j], H[(size_t) slot][(size_t) j]);
        else for (auto& v : H[(size_t) slot][(size_t) j]) v.clear();
    }
    slotIRs[(size_t) slot] = n;
    if (! pending) ++gen;
    numIRs = n;
    return true;
}

void PartitionedFir::convolve (const Chan& c, const std::vector<Spec>& Hj, Spec& dst) noexcept
{
    dst.clear();
    const size_t nb = (size_t) B + 1;
    int q = c.pos;
    for (int p = 0; p < P; ++p)
    {
        const auto& x = c.fdl[(size_t) q];
        const auto& h = Hj[(size_t) p];
        simd::cmac (dst.re.data(), dst.im.data(), x.re.data(), x.im.data(), h.re.data(), h.im.data(), nb);
        if (--q < 0) q = P - 1;
    }
}

void PartitionedFir::inverse (const Spec& src, float* outB) noexcept
{
    fft->inverse (src.re.data(), src.im.data(), tmp.data());
    std::copy (tmp.begin() + B, tmp.begin() + 2 * B, outB);    // valid (non-aliased) half
}

void PartitionedFir::compute (Chan& c) noexcept
{
    // frame = previous block + new block -> spectrum into the frequency-domain delay line
    fft->forward (c.in.data(), c.fdl[(size_t) c.pos].re.data(), c.fdl[(size_t) c.pos].im.data());
    std::copy (c.in.begin() + B, c.in.end(), c.in.begin());                 // keep the newest block

    const int newSlot = gen & 1, oldSlot = c.gen & 1;
    const bool fade = c.gen != gen;
    const int count = std::max (slotIRs[(size_t) newSlot], fade ? slotIRs[(size_t) oldSlot] : 0);

    for (int j = 0; j < count; ++j)
    {
        auto& o = c.out[(size_t) j];
        convolve (c, H[(size_t) newSlot][(size_t) j], acc);
        inverse (acc, o.data());
        if (fade)   // IR change: crossfade old -> new over one partition (no zipper / clicks)
        {
            convolve (c, H[(size_t) oldSlot][(size_t) j], acc2);
            float* old = c.work.data();
            inverse (acc2, old);
            for (int i = 0; i < B; ++i)
            {
                const float w = ((float) i + 0.5f) / (float) B;
                o[(size_t) i] = old[i] + w * (o[(size_t) i] - old[i]);
            }
        }
    }
    for (int j = count; j < maxIRs; ++j) std::fill (c.out[(size_t) j].begin(), c.out[(size_t) j].end(), 0.0f);
    c.gen = gen;
    if (++c.pos >= P) c.pos = 0;
}

//==============================================================================
void BandSplitter::designFromMagnitude (std::vector<float>& h, double sr, int N, const std::function<double (double)>& mag, bool unityDc)
{
    // zero-phase magnitude on a dense grid -> centred impulse -> Hann window (short, symmetric ringing)
    const int M = juce::nextPowerOfTwo (4 * N);
    int fo = 0; while ((1 << fo) < M) ++fo;
    RealFft f (fo);
    std::vector<float> buf ((size_t) (2 * M), 0.0f);
    for (int k = 0; k <= M / 2; ++k)
        buf[(size_t) (2 * k)] = (float) mag ((double) k * sr / (double) M);
    f.performRealOnlyInverseTransform (buf.data());
    h.assign ((size_t) N, 0.0f);
    const int c = N / 2;
    double sum = 0.0;
    for (int n = 1; n < N; ++n)
    {
        const int t = n - c;
        const double w = 0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * (double) t / (double) c);
        h[(size_t) n] = (float) (buf[(size_t) ((t + M) % M)] * w);
        sum += h[(size_t) n];
    }
    if (unityDc && std::abs (sum) > 1e-9) for (auto& v : h) v = (float) (v / sum);   // exact unity at DC
}

void BandSplitter::designMinPhaseFromMagnitude (std::vector<float>& h, double sr, int N, const std::function<double (double)>& mag)
{
    // 1) log magnitude on a dense grid  2) real cepstrum  3) fold the anti-causal part onto the causal
    // part  4) exp of the spectrum -> minimum-phase spectrum  5) impulse response, short fade-out
    const int M = juce::nextPowerOfTwo (8 * N);
    int fo = 0; while ((1 << fo) < M) ++fo;
    RealFft f (fo);
    std::vector<float> buf ((size_t) (2 * M), 0.0f);
    for (int k = 0; k <= M / 2; ++k)
        buf[(size_t) (2 * k)] = (float) std::log (std::max (1e-9, mag ((double) k * sr / (double) M)));
    f.performRealOnlyInverseTransform (buf.data());          // real cepstrum c[n], n = 0..M-1
    for (int n = 1; n < M / 2; ++n) buf[(size_t) n] *= 2.0f;   // fold: causal part doubled,
    std::fill (buf.begin() + M / 2 + 1, buf.end(), 0.0f);    //       anti-causal part removed
    f.performRealOnlyForwardTransform (buf.data());          // log of the min-phase spectrum
    for (int k = 0; k <= M / 2; ++k)
    {
        const double a = std::exp ((double) buf[(size_t) (2 * k)]), ph = buf[(size_t) (2 * k + 1)];
        buf[(size_t) (2 * k)] = (float) (a * std::cos (ph));
        buf[(size_t) (2 * k + 1)] = (float) (a * std::sin (ph));
    }
    f.performRealOnlyInverseTransform (buf.data());
    h.assign ((size_t) N, 0.0f);
    const int fade = std::max (1, N / 8);
    for (int n = 0; n < N; ++n)
    {
        const int t = n - (N - fade);
        const double w = t <= 0 ? 1.0 : 0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * (double) t / (double) fade);
        h[(size_t) n] = (float) (buf[(size_t) n] * w);
    }
}

void BandSplitter::designFromResponse (std::vector<float>& h, double sr, int N, const std::function<double (double)>& mag,
                                       const std::function<double (double)>& phase, bool unityDc)
{
    const int M = juce::nextPowerOfTwo (8 * N);
    int fo = 0; while ((1 << fo) < M) ++fo;
    RealFft f (fo);
    std::vector<float> buf ((size_t) (2 * M), 0.0f);
    for (int k = 0; k <= M / 2; ++k)
    {
        const double hz = (double) k * sr / (double) M, a = mag (hz), ph = (k == 0 || k == M / 2) ? 0.0 : phase (hz);
        buf[(size_t) (2 * k)] = (float) (a * std::cos (ph));
        buf[(size_t) (2 * k + 1)] = (float) (a * std::sin (ph));
    }
    // JUCE's real inverse expects the packed half spectrum; the sign of the imaginary part follows exp(+i w n)
    f.performRealOnlyInverseTransform (buf.data());
    h.assign ((size_t) N, 0.0f);
    const int c = N / 2, flat = c / 2;
    double sum = 0.0;
    for (int n = 1; n < N; ++n)
    {
        const int t = n - c, at = std::abs (t);
        const double w = at <= flat ? 1.0 : 0.5 + 0.5 * std::cos (juce::MathConstants<double>::pi * (double) (at - flat) / (double) (c - flat));
        h[(size_t) n] = (float) (buf[(size_t) ((t + M) % M)] * w);
        sum += h[(size_t) n];
    }
    if (unityDc && std::abs (sum) > 1e-9) for (auto& v : h) v = (float) (v / sum);
}

double BandSplitter::blendWeight (double fc)
{
    // research (Liski 2018: >10 ms group delay is inaudible below 200 Hz): full min-phase character
    // at the bass split, fading to pure linear phase at 6 kHz; very low splits capped at 0.5
    double w = juce::jlimit (0.0, 1.0, 1.0 - std::log2 (fc / 150.0) / std::log2 (6000.0 / 150.0));
    if (fc < 80.0) w = std::min (w, 0.5);
    return w;
}

double BandSplitter::blendPhase (double hz, const float* x, int k, double sr)
{
    // LR4 sum = 2nd-order Butterworth allpass: phase -2 atan2 (sqrt2 u, 1 - u^2), u = f / fc (0 .. -2 pi)
    auto raw = [x, k] (double f)
    {
        double p = 0.0;
        for (int j = 0; j < k; ++j)
        {
            const double u = f / (double) x[j];
            p += blendWeight ((double) x[j]) * -2.0 * std::atan2 (std::sqrt (2.0) * u, 1.0 - u * u);
        }
        return p;
    };
    const double ny = 0.5 * sr, pN = raw (ny);
    const double target = std::round (pN / (2.0 * juce::MathConstants<double>::pi)) * 2.0 * juce::MathConstants<double>::pi;
    const double t0 = 0.6 * ny;
    double s = hz <= t0 ? 0.0 : (hz - t0) / (ny - t0);
    s = s * s * (3.0 - 2.0 * s);                                  // smoothstep: real response at Nyquist
    return raw (hz) + (target - pN) * s;
}

void BandSplitter::designLowpass (std::vector<float>& h, double sr, float fc, int order, int N)
{
    designFromMagnitude (h, sr, N, [fc, order] (double hz) { return 1.0 / (1.0 + std::pow (hz / (double) fc, (double) order)); }, true);
}

void BandSplitter::designBiquads (Biquad& lp, Biquad& lp2, Biquad& hp, Biquad& hp2, Biquad& ap, double sr, float fc, bool lr2)
{
    fc = std::clamp (fc, 10.0f, (float) sr * 0.45f);
    if (lr2)
    {
        // LR2 = two 1st-order Butterworth; HP inverted so LP + HP = 1st-order allpass
        const double K = std::tan (juce::MathConstants<double>::pi * fc / sr);
        const float a1 = (float) ((K - 1.0) / (K + 1.0));
        Biquad l; l.b0 = l.b1 = (float) (K / (1.0 + K)); l.b2 = 0; l.a1 = a1; l.a2 = 0;
        Biquad h; h.b0 = (float) (-1.0 / (1.0 + K)); h.b1 = (float) (1.0 / (1.0 + K)); h.b2 = 0; h.a1 = a1; h.a2 = 0; // sign folded into one stage
        Biquad h2 = h; h2.b0 = -h.b0; h2.b1 = -h.b1;
        Biquad a; a.b0 = a1; a.b1 = 1.0f; a.b2 = 0; a.a1 = a1; a.a2 = 0;
        auto keep = [] (Biquad& dst, const Biquad& src) { dst.b0 = src.b0; dst.b1 = src.b1; dst.b2 = src.b2; dst.a1 = src.a1; dst.a2 = src.a2; };
        keep (lp, l); keep (lp2, l); keep (hp, h); keep (hp2, h2); keep (ap, a);
        return;
    }
    const double w0 = 2.0 * juce::MathConstants<double>::pi * fc / sr;
    const double cw = std::cos (w0), alpha = std::sin (w0) / (2.0 * 0.70710678118654752);
    const double a0 = 1.0 + alpha;
    auto set = [&] (Biquad& q, double b0, double b1, double b2)
    {
        q.b0 = (float) (b0 / a0); q.b1 = (float) (b1 / a0); q.b2 = (float) (b2 / a0);
        q.a1 = (float) (-2.0 * cw / a0); q.a2 = (float) ((1.0 - alpha) / a0);
    };
    set (lp, (1 - cw) / 2, 1 - cw, (1 - cw) / 2);  set (lp2, (1 - cw) / 2, 1 - cw, (1 - cw) / 2);
    set (hp, (1 + cw) / 2, -(1 + cw), (1 + cw) / 2); set (hp2, (1 + cw) / 2, -(1 + cw), (1 + cw) / 2);
    set (ap, 1 - alpha, -2 * cw, 1 + alpha);
}

void BandSplitter::prepare (double sampleRate, int numChannels, int numX, int firLength, int block)
{
    sr = sampleRate > 0 ? sampleRate : 48000.0;
    numCh = std::max (1, numChannels);
    K = std::clamp (numX, 1, maxX);
    iirOnly = firLength <= 0;
    firLen = std::max (32, firLength);
    fir.prepare (iirOnly ? 32 : firLen, iirOnly ? 32 : block, numCh);
    D = iirOnly ? 0 : firLen / 2 + fir.getLatency();
    chans.assign ((size_t) numCh, Chan {});
    for (auto& c : chans)
        for (auto& d : c.dly) d.assign ((size_t) std::max (1, D), 0.0f);
    configured = false;
    setConfig (cfg);
}

void BandSplitter::reset()
{
    fir.reset();
    for (auto& c : chans)
    {
        for (int j = 0; j < maxX; ++j)
        {
            c.lpA[(size_t) j].reset(); c.lpB[(size_t) j].reset(); c.hpA[(size_t) j].reset(); c.hpB[(size_t) j].reset();
            for (auto& b : c.comp) b[(size_t) j].reset();
        }
        for (auto& d : c.dly) std::fill (d.begin(), d.end(), 0.0f);
        c.dpos = 0;
    }
}

void BandSplitter::setConfig (const Config& in)
{
    Config c = in;
    std::array<float, maxX> x {};
    for (int i = 0; i < K; ++i) x[(size_t) i] = std::clamp (c.hz[(size_t) i], 20.0f, (float) sr * 0.42f);
    std::sort (x.begin(), x.begin() + K);
    for (int i = 1; i < K; ++i) x[(size_t) i] = std::max (x[(size_t) i], x[(size_t) i - 1] * 1.05f);   // keep bands apart

    auto near = [] (float a, float b) { return std::abs (a - b) <= 0.002f * std::max (a, b); };
    bool same = configured && c.mode == cfg.mode && c.slope == cfg.slope && near (c.mixHz, cfg.mixHz);
    for (int i = 0; i < K && same; ++i) same = near (x[(size_t) i], sorted[(size_t) i]);
    if (same) return;

    if (iirOnly && (c.mode == XoverMode::Linear || c.mode == XoverMode::Mixed || c.mode == XoverMode::LowPreRing))
        c.mode = XoverMode::MinPhase;   // no FIR available: every crossover is IIR
    int nIIR = 0;
    switch (c.mode)
    {
        case XoverMode::MinPhase: case XoverMode::Analog: nIIR = K; break;
        case XoverMode::Linear: case XoverMode::LowPreRing: nIIR = 0; break;
        case XoverMode::Mixed: while (nIIR < K && x[(size_t) nIIR] < c.mixHz) ++nIIR; break;
    }
    // the FIR part has to be accepted first (it may still be crossfading a previous change)
    const bool blend = c.mode == XoverMode::LowPreRing && ! iirOnly;
    irs.resize ((size_t) (K - nIIR + (blend ? 1 : 0)));
    if (blend)
    {
        const double rate = sr; const auto xs = x; const int k = K;
        auto ph = [rate, xs, k] (double hz) { return blendPhase (hz, xs.data(), k, rate); };
        for (int j = 0; j < K; ++j)
        {
            const double fc = x[(size_t) j], ord = (double) std::clamp (c.slope, 2, 8);
            designFromResponse (irs[(size_t) j], sr, firLen, [fc, ord] (double hz) { return 1.0 / (1.0 + std::pow (hz / fc, ord)); }, ph, true);
        }
        designFromResponse (irs[(size_t) K], sr, firLen, [] (double) { return 1.0; }, ph, true);   // shared allpass for the top band
    }
    else
        for (int j = nIIR; j < K; ++j)
            designLowpass (irs[(size_t) (j - nIIR)], sr, x[(size_t) j], std::clamp (c.slope, 2, 8), firLen);
    if (! iirOnly && ! fir.setIRs (irs)) return;   // try again next block

    const bool structureChanged = ! configured || nIIR != numIIR || (c.mode == XoverMode::Analog) != lr2;
    lr2 = c.mode == XoverMode::Analog;
    numIIR = nIIR;
    for (auto& ch : chans)
        for (int j = 0; j < nIIR; ++j)
        {
            Biquad ap;
            designBiquads (ch.lpA[(size_t) j], ch.lpB[(size_t) j], ch.hpA[(size_t) j], ch.hpB[(size_t) j], ap, sr, x[(size_t) j], lr2);
            for (int b = 0; b < j; ++b)
            {
                auto& q = ch.comp[(size_t) b][(size_t) j];
                q.b0 = ap.b0; q.b1 = ap.b1; q.b2 = ap.b2; q.a1 = ap.a1; q.a2 = ap.a2;
            }
        }
    if (structureChanged)
        for (auto& ch : chans)
            for (int j = 0; j < maxX; ++j)
            {
                ch.lpA[(size_t) j].reset(); ch.lpB[(size_t) j].reset(); ch.hpA[(size_t) j].reset(); ch.hpB[(size_t) j].reset();
                for (auto& b : ch.comp) b[(size_t) j].reset();
            }
    useAp = blend;
    cfg = c; sorted = x; configured = true;
}

void BandSplitter::process (const float* const* in, int numChannels, int n, float* const* const* bands) noexcept
{
    const int nc = std::min (numChannels, numCh);
    const int m = numIIR, nf = K - m;
    float y[PartitionedFir::maxIRs];
    std::array<float, maxBands> b {};

    for (int i = 0; i < n; ++i)              // sample-outer: all channels hit FIR block edges together
        for (int c = 0; c < nc; ++c)
        {
            auto& st = chans[(size_t) c];
            float r = in[c][i];
            for (int j = 0; j < m; ++j)
            {
                b[(size_t) j] = st.lpB[(size_t) j].process (st.lpA[(size_t) j].process (r));
                r = st.hpB[(size_t) j].process (st.hpA[(size_t) j].process (r));
                for (int k = 0; k < j; ++k) b[(size_t) k] = st.comp[(size_t) k][(size_t) j].process (b[(size_t) k]);
            }
            if (iirOnly)
            {
                for (int j = 0; j < m; ++j) bands[j][c][i] = b[(size_t) j];
                bands[K][c][i] = r;
                continue;
            }
            fir.push (c, r, y);

            // delay the IIR bands and the identity path by the FIR latency
            const int dp = st.dpos;
            float out[maxBands];
            for (int j = 0; j < m; ++j)
            {
                float& slot = st.dly[(size_t) j][(size_t) dp];
                out[j] = slot; slot = b[(size_t) j];
            }
            float& rs = st.dly[(size_t) m][(size_t) dp];
            const float rD = rs; rs = r;
            if (++st.dpos >= D) st.dpos = 0;

            // complementary FIR bands: lp1, lp2-lp1, ..., delayed - lpN
            float prev = 0.0f;
            for (int j = 0; j < nf; ++j) { out[m + j] = y[j] - prev; prev = y[j]; }
            out[K] = (useAp ? y[nf] : rD) - prev;   // LowPreRing: top band = shared allpass - lpN
            for (int band = 0; band <= K; ++band) bands[band][c][i] = out[band];
        }
}

} // namespace clarity
