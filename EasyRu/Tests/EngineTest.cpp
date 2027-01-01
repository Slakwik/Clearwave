// Offline self-test for the Clarity-XL engine.
#include "SpectralEngine.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <random>

using namespace clarity;

static double rms (const std::vector<float>& v, size_t from)
{
    double s = 0; size_t n = 0;
    for (size_t i = from; i < v.size(); ++i) { s += (double) v[i] * v[i]; ++n; }
    return std::sqrt (s / std::max<size_t> (1, n));
}

static int e1Frame (double sr) { return sr > 60000.0 ? 4096 : 2048; }   // one STFT frame of the default engine

static void run (SpectralEngine& e, std::vector<float>& L, std::vector<float>& R, const EngineParams& p)
{
    const int block = 480;
    for (size_t pos = 0; pos < L.size(); pos += block)
    {
        const int n = (int) std::min<size_t> (block, L.size() - pos);
        float* ch[2] = { L.data() + pos, R.data() + pos };
        e.process (ch, 2, n, p);
    }
}

int main()
{
    const double sr = 48000.0;
    const size_t N = (size_t) (sr * 4);
    std::mt19937 rng (1);
    std::normal_distribution<float> nd (0.0f, 1.0f);

    // Test signal: chord + drum-like clicks + modulated HF "shimmer" + a resonance whistle
    // birdies: short random tones 4-11 kHz, re-drawn every 25 ms
    std::vector<float> birdies (N, 0.0f);
    {
        std::uniform_real_distribution<double> uf (4000.0, 11000.0), ua (0.0, 0.03);
        double f[4] = {}, a[4] = {}, ph[4] = {};
        for (size_t i = 0; i < N; ++i)
        {
            if (i % 1200 == 0) for (int j = 0; j < 4; ++j) { f[j] = uf (rng); a[j] = ua (rng); }
            double b = 0; for (int j = 0; j < 4; ++j) { ph[j] += 2 * M_PI * f[j] / sr; b += a[j] * std::sin (ph[j]); }
            birdies[i] = (float) b;
        }
    }
    std::vector<float> src (N);
    for (size_t i = 0; i < N; ++i)
    {
        const double t = (double) i / sr;
        double s = 0.15 * std::sin (2 * M_PI * 220 * t) + 0.1 * std::sin (2 * M_PI * 277.2 * t) + 0.08 * std::sin (2 * M_PI * 329.6 * t);
        if (i % 24000 < 200) s += 0.4 * nd (rng) * std::exp (-(double) (i % 24000) / 40.0);
        const double am = 0.5 + 0.5 * std::sin (2 * M_PI * 13 * t) * std::sin (2 * M_PI * 3.1 * t);
        s += 0.02 * am * nd (rng) * std::sin (2 * M_PI * 7000 * t);        // shimmer-ish band
        s += birdies[i];                                                      // AI "birdies"
        s += 0.004 * nd (rng);                                                // dense noise floor
        s += 0.05 * std::sin (2 * M_PI * 3150 * t);                          // stationary whistle
        src[i] = (float) s;
    }

    int fails = 0;

    // 1) Null test: strength 0, resonance 0 -> output == input delayed by latency
    {
        SpectralEngine e; e.prepare (sr, 512, 2);
        EngineParams p; p.strength = 0; p.resDepth = 0; p.kneeDb = 0;
        auto L = src, R = src;
        run (e, L, R, p);
        const int lat = e.getLatencySamples();
        double err = 0, ref = 0;
        for (size_t i = (size_t) lat * 2; i < N; ++i) { const double d = L[i] - src[i - (size_t) lat]; err += d * d; ref += (double) src[i - (size_t) lat] * src[i - (size_t) lat]; }
        const double nullDb = 10 * std::log10 (err / ref + 1e-30);
        std::printf ("[1] null test (latency %d): residual %.1f dB  %s\n", lat, nullDb, nullDb < -80 ? "OK" : "FAIL");
        fails += nullDb < -80 ? 0 : 1;
    }

    // 2) Default settings reduce something, delta + output == input
    {
        SpectralEngine e1, e2; e1.prepare (sr, 512, 2); e2.prepare (sr, 512, 2);
        EngineParams p; p.strength = 1.5f; p.resDepth = 0.8f;
        auto L1 = src, R1 = src, L2 = src, R2 = src;
        run (e1, L1, R1, p);
        EngineParams pd = p; pd.delta = true;
        run (e2, L2, R2, pd);
        const int lat = e1.getLatencySamples();
        double err = 0, ref = 0;
        for (size_t i = (size_t) lat * 2; i < N; ++i) { const double d = (L1[i] + L2[i]) - src[i - (size_t) lat]; err += d * d; ref += (double) src[i - (size_t) lat] * src[i - (size_t) lat]; }
        const double sumDb = 10 * std::log10 (err / ref + 1e-30);
        const double deltaRel = 20 * std::log10 (rms (L2, (size_t) lat * 2) / rms (src, 0));
        std::printf ("[2] out+delta reconstruct: %.1f dB %s | removed energy %.1f dB rel. input | max red %.1f dB\n",
                     sumDb, sumDb < -80 ? "OK" : "FAIL", deltaRel, e1.getMaxReductionDb());
        fails += sumDb < -80 ? 0 : 1;
        fails += (deltaRel < -45 || deltaRel > -3) ? 1 : 0;

        // how much was taken from the whistle vs the chord? (Goertzel-ish via correlation)
        auto toneLevel = [&] (const std::vector<float>& v, double f) {
            double c = 0, s = 0; for (size_t i = N / 2; i < N; ++i) { const double t = (double) i / sr; c += v[i] * std::cos (2 * M_PI * f * t); s += v[i] * std::sin (2 * M_PI * f * t); }
            return 20 * std::log10 (std::sqrt (c * c + s * s) / (double) (N / 2) * 2 + 1e-12); };
        std::vector<float> srcDel (N, 0.0f); for (size_t i = (size_t) lat; i < N; ++i) srcDel[i] = src[i - (size_t) lat];
        std::printf ("    220 Hz chord tone: %.1f -> %.1f dB | 3150 Hz whistle: %.1f -> %.1f dB\n",
                     toneLevel (srcDel, 220), toneLevel (L1, 220), toneLevel (srcDel, 3150), toneLevel (L1, 3150));
    }

    // 2b) Breakdown: which part touches what
    {
        auto toneLevel = [&] (const std::vector<float>& v, double f) {
            double c = 0, s = 0; for (size_t i = N / 2; i < N; ++i) { const double t = (double) i / sr; c += v[i] * std::cos (2 * M_PI * f * t); s += v[i] * std::sin (2 * M_PI * f * t); }
            return 20 * std::log10 (std::sqrt (c * c + s * s) / (double) (N / 2) * 2 + 1e-12); };
        auto bandRms = [&] (const std::vector<float>& v, int lat) {
            // energy of shimmer component estimate: highpass-ish difference at 7 kHz region via simple 2nd-diff
            double e = 0; for (size_t i = N / 2; i + 2 < N; ++i) { const double d = v[i] - 2 * v[i + 1] + v[i + 2]; e += d * d; } (void) lat; return 10 * std::log10 (e + 1e-20); };
        struct Cfg { const char* n; float st, rd; } cfgs[] = { {"art only", 1.5f, 0.0f}, {"res only", 0.0f, 0.8f}, {"both", 1.5f, 0.8f} };
        std::vector<float> ref = src; { SpectralEngine e; e.prepare (sr, 512, 2); EngineParams p; p.strength=0; p.resDepth=0; p.kneeDb=0; auto R = ref; run (e, ref, R, p); }
        for (auto& c : cfgs) {
            SpectralEngine e; e.prepare (sr, 512, 2); EngineParams p; p.strength = c.st; p.resDepth = c.rd;
            auto L = src, R = src; run (e, L, R, p);
            std::printf ("    %-8s chord220 %+.1f  chord330 %+.1f  whistle %+.1f  HF(shimmer) %+.1f dB\n", c.n,
                toneLevel (L,220)-toneLevel (ref,220), toneLevel (L,329.6)-toneLevel (ref,329.6), toneLevel (L,3150)-toneLevel (ref,3150), bandRms (L,0)-bandRms (ref,0));
        }
    }

    // 3) Mono + 96 kHz + bypass
    {
        SpectralEngine e; e.prepare (96000.0, 256, 1);
        EngineParams p; p.bypass = true;
        std::vector<float> m (96000, 0.0f); for (size_t i = 0; i < m.size(); ++i) m[i] = std::sin ((float) i * 0.01f);
        auto o = m; float* ch[1] = { o.data() };
        e.process (ch, 1, (int) o.size(), p);
        const int lat = e.getLatencySamples();
        double err = 0; for (size_t i = (size_t) lat; i < m.size(); ++i) err = std::max (err, (double) std::abs (o[i] - m[i - (size_t) lat]));
        std::printf ("[3] 96k mono bypass latency %d, max err %.2e %s\n", lat, err, err < 1e-6 ? "OK" : "FAIL");
        fails += err < 1e-6 ? 0 : 1;
    }

    // 4) Masking: artifacts next to a loud tone are masked (left alone), the same artifacts in an
    //    empty region stay audible (still reduced); masking 0 changes nothing (default, bit-identical)
    {
        std::vector<float> m (N);
        std::mt19937 r2 (7);
        std::normal_distribution<float> nd2 (0.0f, 1.0f);
        // narrow-band "watery" artifacts: low-passed noise (two one-poles at 40 Hz) on a carrier,
        // i.e. a fluctuating band about 80 Hz wide
        const double lc = std::exp (-2 * M_PI * 40.0 / sr);
        double n1a = 0, n1b = 0, n2a = 0, n2b = 0;
        for (size_t i = 0; i < N; ++i)
        {
            const double t = (double) i / sr;
            n1a = lc * n1a + (1 - lc) * nd2 (r2); n1b = lc * n1b + (1 - lc) * n1a;
            n2a = lc * n2a + (1 - lc) * nd2 (r2); n2b = lc * n2b + (1 - lc) * n2a;
            double s = 0.4 * std::sin (2 * M_PI * 1000.0 * t);                            // loud masker
            s += 0.3 * n1b * std::sin (2 * M_PI * 1150.0 * t);                              // artifact under the masker
            s += 0.3 * n2b * std::sin (2 * M_PI * 9000.0 * t);                              // same artifact, nothing around it
            m[i] = (float) s;
        }
        auto measure = [&] (float maskAmt, float& nearTone, float& farAway, std::vector<float>* outL)
        {
            SpectralEngine e; e.prepare (sr, 512, 2);
            EngineParams p; p.strength = 2.0f; p.detail = 0.8f; p.resDepth = 0.0f; p.nodeAmt = { 0.0f, 0.0f, 0.0f, 0.0f }; p.masking = maskAmt;
            auto L = m, R = m;
            const int block = 480; double sumNear = 0, sumFar = 0; int frames = 0;
            for (size_t pos = 0; pos < L.size(); pos += block)
            {
                const int n = (int) std::min<size_t> (block, L.size() - pos);
                float* ch[2] = { L.data() + pos, R.data() + pos };
                e.process (ch, 2, n, p);
                if (pos > N / 2)
                {
                    double a = 0, b = 0;
                    for (int d = -100; d <= 100; d += 20) { a += e.reductionAt (1150.0f + (float) d); b += e.reductionAt (9000.0f + (float) d); }
                    sumNear += a / 11.0; sumFar += b / 11.0; ++frames;
                }
            }
            nearTone = (float) (sumNear / frames); farAway = (float) (sumFar / frames);
            if (outL) *outL = L;
        };
        float n0, f0, n1, f1;
        std::vector<float> outDefault, outZero;
        measure (0.0f, n0, f0, &outZero);
        {   // masking 0 must equal the engine without the masking code path (default params)
            SpectralEngine e; e.prepare (sr, 512, 2);
            EngineParams p; p.strength = 2.0f; p.detail = 0.8f; p.resDepth = 0.0f; p.nodeAmt = { 0.0f, 0.0f, 0.0f, 0.0f };
            auto L = m, R = m; run (e, L, R, p); outDefault = L;
        }
        measure (1.0f, n1, f1, nullptr);
        std::printf ("[4] masking: reduction next to the tone %.1f -> %.1f dB, in the empty region %.1f -> %.1f dB  %s\n",
                     n0, n1, f0, f1, (n0 > 2.0f && n1 < 0.5f * n0 && f1 > 0.7f * f0 && f0 > 2.0f && outDefault == outZero) ? "OK" : "FAIL");
        fails += (n0 > 2.0f && n1 < 0.5f * n0 && f1 > 0.7f * f0 && f0 > 2.0f && outDefault == outZero) ? 0 : 1;
    }
    // 5) Diagnosis: reduction per frequency band on an AI-like master: chord with overtones, drum hits,
    //    and dense "watery" hash 4-16 kHz (noise in narrow sub-bands, each with its own fast random AM)
    {
        std::vector<float> m (N, 0.0f);
        std::mt19937 r3 (9);
        std::normal_distribution<float> g (0.0f, 1.0f);
        std::uniform_real_distribution<double> u01 (0.0, 1.0);
        const int nSub = 24;
        std::vector<double> fc (nSub), lp1 (nSub, 0.0), lp2 (nSub, 0.0), amT (nSub, 0.5), amS (nSub, 0.5);
        for (int j = 0; j < nSub; ++j) fc[(size_t) j] = 4000.0 * std::pow (4.0, (double) j / (nSub - 1));   // 4..16 kHz
        const double lc = std::exp (-2 * M_PI * 150.0 / sr), amc = std::exp (-1.0 / (0.004 * sr));
        for (size_t i = 0; i < N; ++i)
        {
            const double t = (double) i / sr;
            double s = 0.0;
            for (int h = 1; h <= 16; ++h)   // chord with a natural overtone slope
                for (double f0 : { 220.0, 277.2, 329.6 })
                    if (f0 * h < 16000.0) s += 0.08 / h * std::sin (2 * M_PI * f0 * h * t + h);
            if (i % 12000 < 300) s += 0.3 * g (r3) * std::exp (-(double) (i % 12000) / 60.0);   // drums
            for (int j = 0; j < nSub; ++j)
            {
                if (i % 480 == 0) amT[(size_t) j] = u01 (r3);                                    // new random level every 10 ms
                amS[(size_t) j] = amT[(size_t) j] + amc * (amS[(size_t) j] - amT[(size_t) j]);
                lp1[(size_t) j] = lc * lp1[(size_t) j] + (1 - lc) * g (r3); lp2[(size_t) j] = lc * lp2[(size_t) j] + (1 - lc) * lp1[(size_t) j];
                s += 0.06 * amS[(size_t) j] * lp2[(size_t) j] * std::sin (2 * M_PI * fc[(size_t) j] * t);
            }
            m[i] = (float) s;
        }
        SpectralEngine e; e.prepare (sr, 512, 2);
        EngineParams p;
        auto L = m, R = m;
        const double edges[] = { 1000, 2000, 4000, 6000, 8000, 11000, 16000 };
        double sum[6] = {}; int frames = 0;
        for (size_t pos = 0; pos < L.size(); pos += 480)
        {
            const int n = (int) std::min<size_t> (480, L.size() - pos);
            float* ch[2] = { L.data() + pos, R.data() + pos };
            e.process (ch, 2, n, p);
            if (pos < N / 4) continue;
            for (int b = 0; b < 6; ++b)
            {
                double a = 0; int k = 0;
                for (double f = edges[b]; f < edges[b + 1]; f += 50.0) { a += e.reductionAt ((float) f); ++k; }
                sum[b] += a / k;
            }
            ++frames;
        }
        std::printf ("[5] default CLEAN, mean reduction by band:");
        for (int b = 0; b < 6; ++b) std::printf ("  %.0f-%.0fk %.1f dB", edges[b] / 1000, edges[b + 1] / 1000, sum[b] / frames);
        std::printf ("\n");
    }
    // 6) Hole fill (1.0.3): strongly cleaned "watery" band 5-11 kHz over a chord. (a) 0 % = the engine without fill,
    //    bit-exact; (b) the hole (output vs input energy in the cleaned band) gets shallower, the added energy stays
    //    below the cap (-12 dB of the removed energy) and is steadier than what was removed; (c) switching is
    //    click-free, the output stays finite, fill stops with the signal, mono in -> mono fill; (d) latency unchanged.
    {
        const size_t M = (size_t) (sr * 6);
        std::vector<float> sL (M), sR (M);
        std::mt19937 r6 (11);
        std::normal_distribution<float> g (0.0f, 1.0f);
        std::uniform_real_distribution<double> u01 (0.0, 1.0);
        const int nSub = 16;
        std::vector<double> fc (nSub), lp1 (nSub * 2, 0.0), lp2 (nSub * 2, 0.0), amT (nSub, 0.5), amS (nSub, 0.5);
        for (int j = 0; j < nSub; ++j) fc[(size_t) j] = 5000.0 * std::pow (11000.0 / 5000.0, (double) j / (nSub - 1));
        const double lc = std::exp (-2 * M_PI * 120.0 / sr), amc = std::exp (-1.0 / (0.004 * sr));
        for (size_t i = 0; i < M; ++i)
        {
            const double t = (double) i / sr;
            double s = 0.0;
            for (int h = 1; h <= 8; ++h)
                for (double f0 : { 220.0, 329.6 }) s += 0.06 / h * std::sin (2 * M_PI * f0 * h * t + h);
            double hl = 0.0, hr = 0.0;
            for (int j = 0; j < nSub; ++j)
            {
                if (i % 480 == 0) amT[(size_t) j] = u01 (r6) * u01 (r6);   // sparse, fast random AM ("gurgle")
                amS[(size_t) j] = amT[(size_t) j] + amc * (amS[(size_t) j] - amT[(size_t) j]);
                for (int c = 0; c < 2; ++c)
                {
                    auto& a1 = lp1[(size_t) (2 * j + c)]; auto& a2 = lp2[(size_t) (2 * j + c)];
                    a1 = lc * a1 + (1 - lc) * g (r6); a2 = lc * a2 + (1 - lc) * a1;
                    (c == 0 ? hl : hr) += 0.08 * amS[(size_t) j] * a2 * std::sin (2 * M_PI * fc[(size_t) j] * t + c);
                }
            }
            sL[i] = (float) (s + hl); sR[i] = (float) (s + hr);
        }
        EngineParams p; p.strength = 2.0f; p.detail = 0.8f; p.rangeDb = 24.0f; p.resDepth = 0.0f; p.nodeAmt = { 0.0f, 0.0f, 0.0f, 0.0f };
        auto runFill = [&] (float fill, std::vector<float>& L, std::vector<float>& R, const std::vector<float>& inL, const std::vector<float>& inR,
                            size_t switchAt = 0, float fillAfter = -1.0f) {
            SpectralEngine e; e.prepare (sr, 512, 2); L = inL; R = inR;
            for (size_t pos = 0; pos < L.size(); pos += 480) {
                EngineParams q = p; q.holeFill = (switchAt > 0 && pos >= switchAt) ? fillAfter : fill;
                const int n = (int) std::min<size_t> (480, L.size() - pos);
                float* ch[2] = { L.data() + pos, R.data() + pos }; e.process (ch, 2, n, q); }
            return e.getLatencySamples(); };
        std::vector<float> L0, R0, L1, R1, Lx, Rx;
        int lat0 = 0;
        { SpectralEngine e; e.prepare (sr, 512, 2); L0 = sL; R0 = sR; lat0 = e.getLatencySamples(); run (e, L0, R0, p); }   // no fill field touched
        std::vector<float> Lz, Rz; const int latZ = runFill (0.0f, Lz, Rz, sL, sR);
        const int lat1 = runFill (1.0f, L1, R1, sL, sR);
        const bool exact = Lz == L0 && Rz == R0;

        // band energy via 4096-point Hann STFT, 5.5-10.5 kHz, second half of the file
        juce::dsp::FFT bfft (12);
        auto bandEnergy = [&] (const std::vector<float>& v, size_t shift, double f1, double f2, std::vector<double>* perFrame) {
            std::vector<float> buf (8192); double sum = 0;
            for (size_t s0 = M / 3; s0 + 4096 + shift < M; s0 += 1024) {
                std::fill (buf.begin(), buf.end(), 0.0f);
                for (int n = 0; n < 4096; ++n) buf[(size_t) n] = v[s0 + shift + (size_t) n] * (float) (0.5 - 0.5 * std::cos (2 * M_PI * n / 4096));
                bfft.performFrequencyOnlyForwardTransform (buf.data(), true);
                double e = 0; for (int k = (int) (f1 / sr * 4096); k <= (int) (f2 / sr * 4096); ++k) e += (double) buf[(size_t) k] * buf[(size_t) k];
                sum += e; if (perFrame) perFrame->push_back (10 * std::log10 (e + 1e-20)); }
            return sum; };
        std::vector<float> diffFill (M, 0.0f), removed (M, 0.0f);
        for (size_t i = (size_t) lat0; i < M; ++i) { diffFill[i] = L1[i] - L0[i]; removed[i] = sL[i - (size_t) lat0] - L0[i]; }
        const double eIn = bandEnergy (sL, 0, 5500, 10500, nullptr);
        const double eOut0 = bandEnergy (L0, (size_t) lat0, 5500, 10500, nullptr), eOut1 = bandEnergy (L1, (size_t) lat0, 5500, 10500, nullptr);
        std::vector<double> fFill, fRem;
        const double eFill = bandEnergy (diffFill, (size_t) lat0, 5500, 10500, &fFill), eRem = bandEnergy (removed, (size_t) lat0, 5500, 10500, &fRem);
        const double hole0 = 10 * std::log10 (eOut0 / eIn), hole1 = 10 * std::log10 (eOut1 / eIn), capRel = 10 * std::log10 (eFill / eRem);
        // the cap per 1/3-octave band too
        double worstCap = -100;
        for (double fb = 5600; fb * 1.26 < 10500; fb *= 1.26)
            worstCap = std::max (worstCap, 10 * std::log10 (bandEnergy (diffFill, (size_t) lat0, fb, fb * 1.26, nullptr) / bandEnergy (removed, (size_t) lat0, fb, fb * 1.26, nullptr)));
        auto stdDev = [] (const std::vector<double>& v) { double m = 0, q = 0; for (double x : v) m += x; m /= (double) v.size(); for (double x : v) q += (x - m) * (x - m); return std::sqrt (q / (double) v.size()); };
        // frame-to-frame fluctuation of the band energy (dB): the fill must be steadier than what is removed
        auto flux = [] (const std::vector<double>& v) { double s = 0; for (size_t i = 1; i < v.size(); ++i) s += std::abs (v[i] - v[i - 1]); return s / (double) (v.size() - 1); };
        const double flFill = flux (fFill), flRem = flux (fRem);
        // chord (below 2 kHz) untouched by the fill
        const double lowFill = bandEnergy (diffFill, (size_t) lat0, 150, 1800, nullptr), lowIn = bandEnergy (sL, 0, 150, 1800, nullptr);
        const double lowRel = 10 * std::log10 (lowFill / lowIn + 1e-30);
        const bool okB = hole0 < -6.0 && hole1 > hole0 + 1.5 && capRel <= -12.0 + 0.5 && worstCap <= -11.0 && flFill < flRem && lowRel < -30.0;
        std::printf ("[6] hole fill: 0 %% bit-exact %s | cleaned band 5.5-10.5 kHz: hole %.1f dB -> %.1f dB with 100 %% fill "
                     "| added energy %.1f dB re removed (worst 1/3 oct %.1f, cap %.0f) | fluctuation fill %.1f vs removed %.1f dB/frame (sd %.1f / %.1f) "
                     "| fill below 1.8 kHz %.1f dB re input  %s\n",
                     exact ? "yes" : "NO", hole0, hole1, capRel, worstCap, (double) SpectralEngine::holeFillCapDb, flFill, flRem, stdDev (fFill), stdDev (fRem),
                     lowRel, exact && okB ? "OK" : "FAIL");
        fails += exact && okB ? 0 : 1;
        double h50; { std::vector<float> Lh, Rh; runFill (0.5f, Lh, Rh, sL, sR); h50 = 10 * std::log10 (bandEnergy (Lh, (size_t) lat0, 5500, 10500, nullptr) / eIn); }
        std::printf ("    hole depth at 0 / 50 / 100 %%: %.1f / %.1f / %.1f dB\n", hole0, h50, hole1);

        // (c) switching 0 -> 100 % -> 0: no click (largest sample step around the switches vs. elsewhere), finite,
        //     back to bit-exact after the switch-off has passed through the STFT
        const size_t sw1 = (size_t) (2.0 * sr) / 480 * 480, sw2 = (size_t) (4.0 * sr) / 480 * 480;
        {
            SpectralEngine e; e.prepare (sr, 512, 2); Lx = sL; Rx = sR;
            for (size_t pos = 0; pos < M; pos += 480) {
                EngineParams q = p; q.holeFill = (pos >= sw1 && pos < sw2) ? 1.0f : 0.0f;
                float* ch[2] = { Lx.data() + pos, Rx.data() + pos }; e.process (ch, 2, (int) std::min<size_t> (480, M - pos), q); }
        }
        bool finite = true; for (size_t i = 0; i < M; ++i) finite = finite && std::isfinite (Lx[i]) && std::isfinite (Rx[i]);
        auto maxStep = [&] (const std::vector<float>& v, size_t a, size_t b) { double m = 0; for (size_t i = a; i < b; ++i) m = std::max (m, (double) std::abs (v[i] - v[i - 1])); return m; };
        auto rmsWin = [&] (const std::vector<float>& v, size_t a, size_t b) { double s2 = 0; for (size_t i = a; i < b; ++i) s2 += (double) v[i] * v[i]; return 10 * std::log10 (s2 / (double) (b - a) + 1e-30); };
        const size_t pad = (size_t) e1Frame (sr);
        const double stepSw = std::max (maxStep (Lx, sw1 + (size_t) lat0 - pad, sw1 + (size_t) lat0 + pad), maxStep (Lx, sw2 + (size_t) lat0 - pad, sw2 + (size_t) lat0 + pad));
        const double stepRef = maxStep (L1, sw1 + (size_t) lat0 - pad, sw2 + (size_t) lat0 + pad);   // the steadily filled output in the same span
        // level change over the switch: 20 ms RMS just before vs just after
        const size_t w20 = (size_t) (0.02 * sr);
        double jump = 0;
        for (size_t sw : { sw1, sw2 }) { const size_t c0 = sw + (size_t) lat0; jump = std::max (jump, std::abs (rmsWin (Lx, c0 - w20, c0) - rmsWin (Lx, c0, c0 + w20))); }
        size_t firstDiff = M; for (size_t i = sw2; i < M; ++i) if (Lx[i] != L0[i] || Rx[i] != R0[i]) firstDiff = i;
        const bool backExact = firstDiff < sw2 + (size_t) (2 * lat0 + 4096);   // last differing sample within one frame after the switch
        const bool okC = finite && stepSw <= 1.05 * stepRef && jump < 1.0 && backExact;
        std::printf ("[6c] switching 0 -> 100 -> 0 %%: finite %d, max step at the switches %.4f vs %.4f while filled, 20 ms level jump %.2f dB, "
                     "bit-exact again %d samples after the switch-off  %s\n", finite, stepSw, stepRef, jump, (int) (firstDiff == M ? 0 : firstDiff - sw2), okC ? "OK" : "FAIL");
        fails += okC ? 0 : 1;

        // fill stops with the signal (no noise tail), mono in -> mono fill, uncorrelated stereo -> uncorrelated, energy-matched fill
        std::vector<float> cutL = sL, cutR = sR; const size_t cut = (size_t) (3.0 * sr);
        for (size_t i = cut; i < M; ++i) cutL[i] = cutR[i] = 0.0f;
        std::vector<float> Lc, Rc; runFill (1.0f, Lc, Rc, cutL, cutR);
        const double tail = rmsWin (Lc, cut + (size_t) lat0 + (size_t) (0.1 * sr), cut + (size_t) lat0 + (size_t) (0.3 * sr));
        std::vector<float> Lm, Rm; runFill (1.0f, Lm, Rm, sL, sL);
        const bool mono = Lm == Rm;
        // L/R coherence of the fill in the cleaned band (cross spectrum, 4096 Hann frames), where the input is uncorrelated stereo
        double cLR = 0, eL = 0, eR = 0;
        {
            std::vector<float> fl (8192), fr (8192);
            for (size_t s0 = M / 3; s0 + 4096 < M; s0 += 2048) {
                std::fill (fl.begin(), fl.end(), 0.0f); std::fill (fr.begin(), fr.end(), 0.0f);
                for (int n = 0; n < 4096; ++n) { const float w = (float) (0.5 - 0.5 * std::cos (2 * M_PI * n / 4096));
                    fl[(size_t) n] = (L1[s0 + (size_t) n] - L0[s0 + (size_t) n]) * w; fr[(size_t) n] = (R1[s0 + (size_t) n] - R0[s0 + (size_t) n]) * w; }
                bfft.performRealOnlyForwardTransform (fl.data(), true); bfft.performRealOnlyForwardTransform (fr.data(), true);
                for (int k = (int) (5500.0 / sr * 4096); k <= (int) (10500.0 / sr * 4096); ++k) {
                    const double ar = fl[(size_t) (2 * k)], ai = fl[(size_t) (2 * k + 1)], br = fr[(size_t) (2 * k)], bi = fr[(size_t) (2 * k + 1)];
                    cLR += ar * br + ai * bi; eL += ar * ar + ai * ai; eR += br * br + bi * bi; } }
        }
        const double corr = cLR / std::sqrt (eL * eR), balDb = 10 * std::log10 (eL / eR);
        const bool okS = tail < -100.0 && mono && std::abs (corr) < 0.2 && std::abs (balDb) < 1.0 && latZ == lat0 && lat1 == lat0;
        std::printf ("[6d] fill 100 %%: level 100-300 ms after the input stops %.0f dB, mono in -> L == R %d, stereo fill L/R correlation (cleaned band, uncorrelated input) %.2f, "
                     "L/R energy %+.2f dB, latency %d = %d  %s\n", tail, mono, corr, balDb, lat1, lat0, okS ? "OK" : "FAIL");
        fails += okS ? 0 : 1;

        // Delta keeps meaning "difference to the input": with fill, Delta = removed - filled, so output + delta = input
        std::vector<float> Ld, Rd;
        { SpectralEngine e; e.prepare (sr, 512, 2); Ld = sL; Rd = sR; EngineParams q = p; q.holeFill = 1.0f; q.delta = true; run (e, Ld, Rd, q); }
        double err = 0, ref = 0;
        for (size_t i = (size_t) lat0 * 2; i < M; ++i) { const double d = (L1[i] + Ld[i]) - sL[i - (size_t) lat0]; err += d * d; ref += (double) sL[i - (size_t) lat0] * sL[i - (size_t) lat0]; }
        const double recDb = 10 * std::log10 (err / ref + 1e-30);
        const double dRem = 10 * std::log10 (bandEnergy (Ld, (size_t) lat0, 5500, 10500, nullptr) / eRem);
        std::printf ("[6e] delta with 100 %% fill: output + delta = input (%.1f dB), delta band energy %+.2f dB re removed-only  %s\n",
                     recDb, dRem, recDb < -80 ? "OK" : "FAIL");
        fails += recDb < -80 ? 0 : 1;
    }
    {   // [7] RealFft against juce::dsp::FFT, every size the plugin uses
        double errF = 0, errI = 0;
        for (int order = 5; order <= 15; ++order)
        {
            const size_t n = (size_t) 1 << order;
            juce::dsp::FFT ref (order); clarity::RealFft fast (order);
            std::vector<float> x (2 * n, 0.0f);
            for (size_t i = 0; i < n; ++i) x[i] = nd (rng);
            auto a = x, b = x;
            ref.performRealOnlyForwardTransform (a.data(), true); fast.performRealOnlyForwardTransform (b.data());
            double peak = 0, e = 0;
            for (size_t i = 0; i < n + 2; ++i) { peak = std::max (peak, (double) std::abs (a[i])); e = std::max (e, (double) std::abs (a[i] - b[i])); }
            errF = std::max (errF, e / peak);
            fast.performRealOnlyInverseTransform (b.data());
            for (size_t i = 0; i < n; ++i) errI = std::max (errI, (double) std::abs (b[i] - x[i]));
        }
        const bool ok = errF < 1e-6 && errI < 5e-6;
        std::printf ("[7]  RealFft vs. JUCE, 32..32768 points: max rel. error %.1e, round trip %.1e  %s\n", errF, errI, ok ? "OK" : "FAIL");
        fails += ok ? 0 : 1;
    }
    {   // [8] SIMD median = sorting, bit for bit
        bool ok = true;
        for (int n = 1; n <= 31; n += 2)
            for (int r = 0; r < 200; ++r)
            {
                clarity::simd::F4 v[32]; std::vector<float> lane[4];
                for (int i = 0; i < n; ++i)
                {
                    float t[4]; for (int l = 0; l < 4; ++l) { t[l] = std::round (nd (rng) * 4.0f); lane[l].push_back (t[l]); }   // with ties
                    v[i] = clarity::simd::F4::load (t);
                }
                float m[4]; clarity::simd::median (v, n).store (m);
                for (int l = 0; l < 4; ++l) { std::sort (lane[l].begin(), lane[l].end()); ok = ok && m[l] == lane[l][(size_t) n / 2]; }
            }
        std::printf ("[8]  SIMD median = sorted median  %s\n", ok ? "OK" : "FAIL");
        fails += ok ? 0 : 1;
    }
    std::printf (fails == 0 ? "ALL TESTS PASSED\n" : "%d TEST(S) FAILED\n", fails);
    return fails;
}
