// Offline checks for the 1.4.0 measurement + TRANSIENT stage (no JUCE needed).
#include "../Source/Loudness.h"
#include "../Source/TransientStage.h"
#include "../Source/TransientCore.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace clarity;
static int failures = 0;
static void check (bool ok, const char* what) { std::printf ("%s  %s\n", ok ? "OK  " : "FAIL", what); if (! ok) ++failures; }
static const double pi = 3.14159265358979323846;

static float lufsOfSine (double sr, double hz, double dbfs, bool stereo)
{
    LoudnessMeter m; m.prepare (sr, stereo ? 2 : 1);
    const int n = (int) (sr * 6);
    std::vector<float> x ((size_t) n);
    const double a = std::pow (10.0, dbfs / 20.0);
    for (int i = 0; i < n; ++i) x[(size_t) i] = (float) (a * std::sin (2 * pi * hz * i / sr));
    m.process (x.data(), stereo ? x.data() : nullptr, n);
    return m.integrated();
}

static double rmsDb (const std::vector<float>& x, int from, int to)
{
    double s = 0; for (int i = from; i < to; ++i) s += (double) x[(size_t) i] * x[(size_t) i];
    return 10 * std::log10 (s / std::max (1, to - from) + 1e-30);
}

int main()
{
    // ---------------- loudness (BS.1770 / EBU tech 3341 style)
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        const float l = lufsOfSine (sr, 997.0, -23.0, true);
        char b[128]; std::snprintf (b, sizeof b, "997 Hz -23 dBFS stereo @ %.0f -> %.2f LUFS (target -23.0 +-0.1)", sr, l);
        check (std::abs (l + 23.0f) < 0.1f, b);
    }
    {
        const float l = lufsOfSine (48000, 997.0, -20.0, false);
        char b[128]; std::snprintf (b, sizeof b, "997 Hz -20 dBFS mono -> %.2f LUFS (target -23.01)", l);
        check (std::abs (l + 23.01f) < 0.1f, b);
    }
    {   // gating: 10 s at -20 then 10 s at -60 (relative gate drops the quiet part) -> -20
        const double sr = 48000; LoudnessMeter m; m.prepare (sr, 2);
        const int n = (int) sr * 10; std::vector<float> x ((size_t) n);
        for (double db : { -20.0, -60.0 })
        {
            for (int i = 0; i < n; ++i) x[(size_t) i] = (float) (std::pow (10.0, db / 20) * std::sin (2 * pi * 997 * i / sr));
            m.process (x.data(), x.data(), n);
        }
        char b[128]; std::snprintf (b, sizeof b, "gating -20/-60 dBFS -> %.2f LUFS (target -20.0)", m.integrated());
        check (std::abs (m.integrated() + 20.0f) < 0.15f, b);
        m.requestReset(); m.process (x.data(), x.data(), 16);
        check (m.integrated() < -199.0f, "reset clears the measurement");
    }
    {   // true peak: fs/4 sine with 45 deg phase: samples at 0.707, true peak 1.0
        const double sr = 48000; LoudnessMeter m; m.prepare (sr, 1);
        std::vector<float> x (48000);
        for (int i = 0; i < 48000; ++i) x[(size_t) i] = (float) std::sin (2 * pi * 12000 * i / sr + pi / 4);
        m.process (x.data(), nullptr, 48000);
        char b[128]; std::snprintf (b, sizeof b, "true peak fs/4 (+45 deg): %.2f dBTP (sample peak -3.01, target 0 +-0.5)", m.truePeakDb());
        check (std::abs (m.truePeakDb()) < 0.5f, b);
    }

    // ---------------- TRANSIENT stage
    const double sr = 48000;
    auto runStage = [&] (std::vector<float>& L, std::vector<float>& R, const TransientParams& p, int& lat, int* clicks = nullptr)
    {
        TransientStage st; st.prepare (sr, 2); lat = st.getLatencySamples();
        float* ch[2] = { L.data(), R.data() };
        for (int pos = 0; pos < (int) L.size(); pos += 512)
        {
            const int n = std::min (512, (int) L.size() - pos);
            float* c2[2] = { ch[0] + pos, ch[1] + pos };
            st.process (c2, 2, n, p, true);
        }
        if (clicks) *clicks = st.clicksFound();
    };
    const int N = (int) sr * 2;
    std::mt19937 rng (7); std::normal_distribution<float> nd (0.0f, 1.0f);
    std::vector<float> music ((size_t) N);
    for (int i = 0; i < N; ++i)   // tonal bed + quiet noise (some HF to measure against)
        music[(size_t) i] = (float) (0.3 * std::sin (2 * pi * 300 * i / sr) + 0.1 * std::sin (2 * pi * 1100 * i / sr)) + 0.003f * nd (rng);

    {   // neutral: everything off -> delayed input, bit-exact
        auto L = music, R = music; int lat = 0;
        runStage (L, R, TransientParams {}, lat);
        bool exact = true;
        for (int i = lat; i < N; ++i) exact &= L[(size_t) i] == music[(size_t) (i - lat)];
        char b[128]; std::snprintf (b, sizeof b, "neutral = delayed input bit-exact (latency %d = %.2f ms)", lat, lat * 1000.0 / sr);
        check (exact, b);
    }
    {   // de-click on, attack/sustain 0: clicks lowered, music untouched elsewhere, untouched channel bit-exact
        auto L = music, R = music;
        std::vector<int> at;
        for (int c = 0; c < 8; ++c)
        {
            const int s0 = 4000 + c * 11000; at.push_back (s0);
            for (int i = 0; i < 48; ++i)   // 1 ms metallic snap at 6 kHz, ~20x the HF level
                L[(size_t) (s0 + i)] += (float) (0.15 * std::sin (2 * pi * 6000 * i / sr) * std::sin (pi * i / 48.0));
        }
        // 40 ms hi-hat burst (should be left alone)
        const int hh = 96000 + 2000;
        for (int i = 0; i < 1920; ++i) L[(size_t) (hh + i)] += 0.08f * nd (rng) * (float) std::exp (-i / 900.0);
        auto L0 = L, R0 = R;
        TransientParams p; p.declickOn = true; p.declickAmount = 1.0f; p.declickSens = 0.5f;
        int lat = 0, clicks = 0; runStage (L, R, p, lat, &clicks);

        double worst = -1e9;
        for (int s0 : at)
        {
            auto hpEnergy = [&] (const std::vector<float>& v, int off) { double e = 0; for (int i = 0; i < 48; ++i) { const double d = v[(size_t) (s0 + off + i)] - music[(size_t) (s0 + i)]; e += d * d; } return e; };
            const double before = hpEnergy (L0, 0), after = hpEnergy (L, lat);
            worst = std::max (worst, 10 * std::log10 (after / before));
        }
        char b[160]; std::snprintf (b, sizeof b, "8 clicks found (%d), lowered by at least %.1f dB (target <= -10)", clicks, -worst);
        check (clicks >= 8 && worst < -10.0, b);

        double hhDiff = 0; for (int i = 0; i < 1920; ++i) hhDiff = std::max (hhDiff, (double) std::abs (L[(size_t) (hh + lat + i)] - L0[(size_t) (hh + i)]));
        std::snprintf (b, sizeof b, "40 ms hi-hat untouched (max diff %.2g)", hhDiff);
        check (hhDiff < 1e-6, b);

        bool rExact = true; for (int i = lat; i < N; ++i) rExact &= R[(size_t) i] == R0[(size_t) (i - lat)];
        check (rExact, "right channel (no clicks) bit-exact");

        // low band untouched around a click: compare the 300 Hz content of a click region
        double lowErr = 0;
        for (int s0 : at)
            for (int i = -200; i < 248; ++i)
            {
                const double outMinusIn = L[(size_t) (s0 + lat + i)] - L0[(size_t) (s0 + i)];
                (void) outMinusIn;
            }
        // energy of the change below 2 kHz: low-pass the difference with a moving average of 24 samples (~2 kHz null)
        std::vector<float> diff ((size_t) N, 0.0f);
        for (int i = lat; i < N; ++i) diff[(size_t) i] = L[(size_t) i] - L0[(size_t) (i - lat)];
        for (int s0 : at)
        {
            double acc = 0; int cnt = 0;
            for (int i = s0 + lat - 300; i < s0 + lat + 300; ++i)
            {
                double m = 0; for (int k = 0; k < 24; ++k) m += diff[(size_t) (i - k)]; m /= 24;
                acc += m * m; ++cnt;
            }
            lowErr = std::max (lowErr, std::sqrt (acc / cnt));
        }
        std::snprintf (b, sizeof b, "change below ~2 kHz near clicks tiny (rms %.2g, target < 2e-3)", lowErr);
        check (lowErr < 2e-3, b);
    }
    {   // 1.5.0: a broadband transient (impulse / drum click: energy below 2.5 kHz too) is not a codec snap
        auto L = music, R = music;
        std::vector<int> at;
        for (int c = 0; c < 6; ++c)
        {
            const int s0 = 6000 + c * 14000; at.push_back (s0);
            L[(size_t) s0] += 0.8f; L[(size_t) s0 + 1] -= 0.3f;   // sharp broadband click (bass to treble)
            for (int i = 0; i < 2400; ++i)                          // with a low-frequency body, like a kick / tom
                L[(size_t) (s0 + i)] += (float) (0.6 * std::sin (2 * pi * 120 * i / sr) * std::exp (-i / 600.0));
        }
        auto L0 = L;
        TransientParams p; p.declickOn = true; p.declickAmount = 1.0f; p.declickSens = 0.5f;
        int lat = 0, clicks = 0; runStage (L, R, p, lat, &clicks);
        double maxDiff = 0;
        for (int i = lat; i < N; ++i) maxDiff = std::max (maxDiff, (double) std::abs (L[(size_t) i] - L0[(size_t) (i - lat)]));
        char b[160]; std::snprintf (b, sizeof b, "6 broadband transients left alone (clicks %d, max diff %.2g)", clicks, maxDiff);
        check (clicks == 0 && maxDiff < 1e-6, b);
    }
    {   // transient core (1.5: used per band in the SHAPER hub): attack +/-100 % and sustain +100 %; zero = bit-exact
        std::vector<float> drum ((size_t) N, 0.0f);
        for (int b0 = 2400; b0 + 9600 < N; b0 += 24000)
            for (int i = 0; i < 9600; ++i) drum[(size_t) (b0 + i)] = (float) (0.5 * std::exp (-i / 2400.0) * std::sin (2 * pi * 120 * i / sr));
        auto shape = [&] (float a, float su)
        {
            TransientCore tc; tc.prepare (sr); auto v = drum;
            for (auto& x : v) { tc.feed (std::abs (x)); x *= tc.gain (a, su); }
            return v;
        };
        auto onsetVsTail = [&] (const std::vector<float>& v)
        {
            const int b0 = 24000 + 2400;
            return rmsDb (v, b0, b0 + 240) - rmsDb (v, b0 + 4800, b0 + 7200);
        };
        const double ref = onsetVsTail (drum);
        for (float a : { 1.0f, -1.0f })
        {
            const double d = onsetVsTail (shape (a, 0.0f)) - ref;
            char b[128]; std::snprintf (b, sizeof b, "attack %+.0f %%: onset/tail changes by %+.1f dB", a * 100, d);
            check (a > 0 ? d > 3.0 : d < -3.0, b);
        }
        {
            const double d = onsetVsTail (shape (0.0f, 1.0f)) - ref;
            char b[128]; std::snprintf (b, sizeof b, "sustain +100 %%: onset/tail changes by %+.1f dB (tail louder)", d);
            check (d < -3.0, b);
        }
        {
            const auto z = shape (0.0f, 0.0f);
            check (z == drum, "attack / sustain 0: bit-exact");
        }
    }
    std::printf (failures == 0 ? "TRANSIENT TESTS PASSED\n" : "%d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
