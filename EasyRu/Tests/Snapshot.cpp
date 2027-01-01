// Renders the editor to PNG with live audio (headless check of layout)
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "TruePeakGuard.h"
#include <random>

static int procTest()
{
    const double sr = 48000; const int bs = 480; int fails = 0;
    auto run = [&] (std::function<void (ClarityAudioProcessor&)> setup, double f, std::vector<float>& out, int& lat) {
        ClarityAudioProcessor proc; proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs); setup (proc);
        lat = proc.getLatencySamples(); juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; out.clear();
        for (int b = 0; b < 400; ++b) { for (int i = 0; i < bs; ++i) { float x = (float) (0.25 * std::sin (2 * M_PI * f * (b * bs + i) / sr)); buf.setSample (0, i, x); buf.setSample (1, i, x); }
            proc.processBlock (buf, midi); for (int i = 0; i < bs; ++i) out.push_back (buf.getSample (0, i)); } };
    auto setP = [] (ClarityAudioProcessor& p, const char* id, float v) { auto* prm = p.apvts.getParameter (id); prm->setValueNotifyingHost (prm->convertTo0to1 (v)); };
    auto errVsDelayed = [&] (const std::vector<float>& o, int lat, double f) { double e = 0; for (size_t i = (size_t) lat + 20000; i < o.size(); ++i) e = std::max (e, std::abs (o[i] - 0.25 * std::sin (2 * M_PI * f * (double) (i - (size_t) lat) / sr))); return e; };
    auto level = [&] (const std::vector<float>& o, double f) { double c = 0, s2 = 0; size_t n0 = o.size() / 2; for (size_t i = n0; i < o.size(); ++i) { c += o[i] * std::cos (2 * M_PI * f * i / sr); s2 += o[i] * std::sin (2 * M_PI * f * i / sr); } return 20 * std::log10 (std::sqrt (c * c + s2 * s2) / (o.size() - n0) * 2); };
    std::vector<float> o; int lat = 0;
    {   // 1.5.9: OUT CLIP ceiling is a TRUE-PEAK ceiling at the very end, without the aliasing of a hard clamp
        auto truePeakDb = [&] (const std::vector<float>& v) {   // independent check: 16x windowed-sinc interpolation
            const int U = 16, H = 32; double m = 0;
            for (size_t i = v.size() / 2; i + H < v.size(); ++i)
                for (int f = 0; f < U; ++f) {
                    const double t = (double) i + (double) f / U; double y = 0;
                    for (int k = -H + 1; k <= H; ++k) { const double x = t - (double) ((long) i + k);
                        const double w = 0.5 + 0.5 * std::cos (M_PI * x / H); y += v[(size_t) ((long) i + k)] * (std::abs (x) < 1e-9 ? 1.0 : std::sin (M_PI * x) / (M_PI * x)) * w; }
                    m = std::max (m, std::abs (y)); }
            return 20 * std::log10 (m + 1e-12); };
        auto residualDb = [&] (const std::vector<float>& v, double f) {   // everything except the fundamental, re fundamental
            const size_t n0 = v.size() / 2, N = v.size() - n0; double c = 0, s2 = 0;
            for (size_t i = n0; i < v.size(); ++i) { c += v[i] * std::cos (2 * M_PI * f * i / sr); s2 += v[i] * std::sin (2 * M_PI * f * i / sr); }
            c *= 2.0 / N; s2 *= 2.0 / N; double e = 0, ef = 0;
            for (size_t i = n0; i < v.size(); ++i) { const double fit = c * std::cos (2 * M_PI * f * i / sr) + s2 * std::sin (2 * M_PI * f * i / sr); e += (v[i] - fit) * (v[i] - fit); ef += fit * fit; }
            return 10 * std::log10 (e / ef + 1e-20); };
        auto setup = [&] (int mode, float outDb) { return [=, &setP] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::satOn, 1); setP (p, ParamID::clipOn, 1);
            setP (p, ParamID::clipMode, (float) mode); setP (p, ParamID::clipCeil, -6); setP (p, ParamID::input, 12); setP (p, ParamID::autoGain, 1); setP (p, ParamID::output, outDb); }; };
        double worst = -100;
        for (int mode : { 0, 1 })
            for (float outDb : { 0.0f, 6.0f })
                for (double f : { 997.0, 7919.0 })
                { run (setup (mode, outDb), f, o, lat); worst = std::max (worst, truePeakDb (o)); }
        std::printf ("out clip is a true-peak ceiling (auto gain on, Volume Out 0/+6, soft/hard, 1k/7.9k): max true peak %.2f dBTP vs ceiling -6 %s\n", worst, worst <= -5.9 ? "OK" : "FAIL");
        fails += worst <= -5.9 ? 0 : 1;
        // aliasing: 5 kHz pushed 6 dB over the ceiling by Volume Out; guard vs the 1.5.8 hard clamp
        run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::satOn, 1); setP (p, ParamID::clipOn, 1); setP (p, ParamID::clipMode, 1);
                             setP (p, ParamID::clipCeil, -6); setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 6); setP (p, ParamID::input, 12); }, 5003.0, o, lat);
        const double rGuard = residualDb (o, 5003.0), tpGuard = truePeakDb (o);
        clarity::TruePeakGuard::testHardClamp = true;
        run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::satOn, 1); setP (p, ParamID::clipOn, 1); setP (p, ParamID::clipMode, 1);
                             setP (p, ParamID::clipCeil, -6); setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 6); setP (p, ParamID::input, 12); }, 5003.0, o, lat);
        clarity::TruePeakGuard::testHardClamp = false;
        const double rClamp = residualDb (o, 5003.0), tpClamp = truePeakDb (o);
        std::printf ("5 kHz, 6 dB over the ceiling: distortion+aliasing %.1f dB (hard clamp 1.5.8: %.1f dB), true peak %.2f dBTP (clamp: %.2f) %s\n",
                     rGuard, rClamp, tpGuard, tpClamp, (rGuard < rClamp - 20.0 && tpGuard <= -5.9) ? "OK" : "FAIL");
        fails += (rGuard < rClamp - 20.0 && tpGuard <= -5.9) ? 0 : 1;
    }
    if (std::getenv ("CLARITY_CLIPSTUDY"))   // where should OUT CLIP sit? peak at the output vs. its ceiling (-6 dBFS, input +12 dB = 0 dBFS peaks)
    {
        auto peakDb = [&] (const std::vector<float>& v) { float m = 0; for (size_t i = v.size() / 2; i < v.size(); ++i) m = std::max (m, std::abs (v[i])); return 20 * std::log10 (m + 1e-12f); };
        struct Case { const char* name; std::function<void (ClarityAudioProcessor&)> f; };
        const Case cases[] = {
            { "clip only, auto gain off", [&] (auto& p) { setP (p, ParamID::autoGain, 0); } },
            { "clip, auto gain off, CLEAN+RESYNTH+MOTION off", [&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::cleanOn, 0); setP (p, ParamID::enhanceOn, 0); setP (p, ParamID::motionOn, 0); } },
            { "clip + auto gain on (default)", [&] (auto& p) { setP (p, ParamID::autoGain, 1); } },
            { "clip + Volume Out +3 dB", [&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 3); } },
            { "clip + band drive 12 dB, auto gain on", [&] (auto& p) { setP (p, ParamID::autoGain, 1); setP (p, ParamID::sp (1, "On").toRawUTF8(), 1); setP (p, ParamID::sp (1, "Drive").toRawUTF8(), 12); } },
        };
        for (auto& c : cases)
            for (double f : { 60.0, 100.0, 140.0, 200.0, 400.0, 1000.0 })
            {
                run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::satOn, 1); setP (p, ParamID::clipOn, 1);
                                     setP (p, ParamID::clipMode, 1); setP (p, ParamID::clipCeil, -6); setP (p, ParamID::input, 12); c.f (p); }, f, o, lat);
                std::printf ("CLIPSTUDY %-40s %6.0f Hz: output peak %+6.2f dBFS (ceiling -6.00)\n", c.name, f, peakDb (o));
            }
        return 0;
    }
    run ([&] (auto& p) { setP (p, ParamID::bypass, 1); }, 1000, o, lat);
    double e = errVsDelayed (o, lat, 1000); std::printf ("bypass: latency %d samples (%.1f ms), max err %.2e %s\n", lat, lat / sr * 1000, e, e < 1e-6 ? "OK" : "FAIL"); fails += e < 1e-6 ? 0 : 1;
    {   // 1.0.2 level-matched A/B (Bypass + MATCH): default off = bit-exact, matched loudness, no clicks
        auto signal = [&] (long long i, int ch) {   // deterministic "music": 2 tones + noise, stereo
            uint32_t h = (uint32_t) (i * 2654435761u) ^ (uint32_t) (ch * 0x9E3779B9u); h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            const double nz = ((double) (h & 0xffff) / 65535.0 - 0.5) * 0.12;
            return (float) (0.15 * std::sin (2 * M_PI * 220 * i / sr) + 0.08 * std::sin (2 * M_PI * 1500 * i / sr + ch) + nz); };
        struct Step { int block; const char* id; float v; };
        // runs blocks of the test signal, changing parameters at given blocks; returns L, R and the input
        int guardLat = 0;
        auto runSeq = [&] (std::function<void (ClarityAudioProcessor&)> setup, std::vector<Step> steps, int blocks,
                           std::vector<float>& L, std::vector<float>& R, int& latency, bool sine = false, ClarityAudioProcessor** keep = nullptr) {
            auto* proc = new ClarityAudioProcessor(); proc->setPlayConfigDetails (2, 2, sr, bs); proc->prepareToPlay (sr, bs); setup (*proc);
            latency = proc->getLatencySamples(); juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; L.clear(); R.clear();
            for (int b = 0; b < blocks; ++b) {
                for (auto& st : steps) if (st.block == b) setP (*proc, st.id, st.v);
                for (int i = 0; i < bs; ++i) { const long long t = (long long) b * bs + i;
                    buf.setSample (0, i, sine ? (float) (0.25 * std::cos (2 * M_PI * 1000 * (double) (t + latency - guardLat) / sr)) : signal (t, 0));
                    buf.setSample (1, i, sine ? (float) (0.25 * std::cos (2 * M_PI * 1000 * (double) (t + latency - guardLat) / sr)) : signal (t, 1)); }
                proc->processBlock (buf, midi);
                for (int i = 0; i < bs; ++i) { L.push_back (buf.getSample (0, i)); R.push_back (buf.getSample (1, i)); } }
            if (keep) *keep = proc; else delete proc; };
        auto lufs = [&] (const std::vector<float>& L, const std::vector<float>& R, size_t from) {   // BS.1770 short-term of 3 s
            clarity::LoudnessMeter m; m.prepare (sr, 2); m.process (L.data() + from, R.data() + from, (int) (3 * sr)); return (double) m.shortTerm(); };
        std::vector<float> L, R; int la = 0;
        { clarity::TruePeakGuard g; g.prepare (sr, 2); guardLat = g.getLatencySamples(); }   // bypass switches before it
        const int blk = (int) (sr / bs);   // blocks per second
        // (a) MATCH defaults to off: after 5 s of louder processing, bypass is still bit-exact
        bool defOff = false;
        { ClarityAudioProcessor p; defOff = p.apvts.getRawParameterValue (ParamID::abMatch)->load() < 0.5f; }
        runSeq ([&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 6); }, { { 5 * blk, ParamID::bypass, 1 } }, 9 * blk, L, R, la);
        double eA = 0;
        for (size_t i = (size_t) (5 * blk * bs) + (size_t) la; i < L.size(); ++i)
            eA = std::max ({ eA, (double) std::abs (L[i] - signal ((long long) i - la, 0)), (double) std::abs (R[i] - signal ((long long) i - la, 1)) });
        std::printf ("A/B match (a) default %s, bypass after louder processing: max err %.1e (bit-exact) %s\n", defOff ? "off" : "ON", eA, defOff && eA == 0.0 ? "OK" : "FAIL");
        fails += defOff && eA == 0.0 ? 0 : 1;
        // (b) processing that changes the loudness by several dB: Bypass + MATCH within 0.5 LU of the processed output
        struct Case { const char* name; std::function<void (ClarityAudioProcessor&)> f; };
        const Case cases[] = {
            { "Volume Out +6 dB", [&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 6); } },
            { "Volume Out -8 dB", [&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, -8); } },
            { "Shaper mid drive 12 dB + Volume In +4", [&] (auto& p) { setP (p, ParamID::autoGain, 0); setP (p, ParamID::ioLink, 0); setP (p, ParamID::input, 4);
                setP (p, ParamID::sp (1, "On").toRawUTF8(), 1); setP (p, ParamID::sp (1, "Drive").toRawUTF8(), 12); } },
        };
        for (auto& c : cases)
        {
            runSeq ([&] (auto& p) { c.f (p); setP (p, ParamID::abMatch, 1); }, { { 7 * blk, ParamID::bypass, 1 } }, 11 * blk, L, R, la);
            const double wet = lufs (L, R, (size_t) (4 * blk * bs)), byp = lufs (L, R, (size_t) (8 * blk * bs));
            runSeq ([&] (auto& p) { c.f (p); }, { { 7 * blk, ParamID::bypass, 1 } }, 11 * blk, L, R, la);
            const double plain = lufs (L, R, (size_t) (8 * blk * bs));
            const bool ok = std::abs (byp - wet) < 0.5 && std::abs (plain - wet) > 2.0;
            std::printf ("A/B match (b) %-38s processed %.2f LUFS, bypass+match %.2f (diff %+.2f LU), plain bypass %.2f (diff %+.2f) %s\n",
                         c.name, wet, byp, byp - wet, plain, plain - wet, ok ? "OK" : "FAIL"); fails += ok ? 0 : 1;
        }
        // (c) no clicks: 1 kHz cosine (phased so the switch points land on a peak at the output), Volume Out +6 dB (neutral otherwise). MATCH toggled while bypassed glides;
        //     Bypass toggled with MATCH on lands on the same level (plain bypass jumps by 6 dB)
        const double stepSine = 2 * std::sin (M_PI * 1000 / sr);   // max |x[n]-x[n-1]| per unit amplitude
        auto maxStepRel = [&] (const std::vector<float>& v, size_t a, size_t b) {   // worst step relative to the local amplitude
            double worst = 0; for (size_t i = a; i < b; ++i) { double pk = 1e-9; for (size_t k = i - 48; k <= i; ++k) pk = std::max (pk, (double) std::abs (v[k]));
                worst = std::max (worst, std::abs (v[i] - v[i - 1]) / (pk * stepSine)); } return worst; };
        auto neutral = [&] (ClarityAudioProcessor& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0);
                                                        setP (p, ParamID::autoGain, 0); setP (p, ParamID::output, 6); };
        runSeq (neutral, { { 5 * blk, ParamID::bypass, 1 }, { 6 * blk, ParamID::abMatch, 1 }, { 7 * blk, ParamID::abMatch, 0 }, { 8 * blk, ParamID::abMatch, 1 } },
                9 * blk, L, R, la, true);
        const double sMatch = maxStepRel (L, (size_t) (5 * blk * bs) + 100, L.size());
        double lvlOn = 0; for (size_t i = (size_t) (7 * blk * bs) - 4800; i < (size_t) (7 * blk * bs); ++i) lvlOn = std::max (lvlOn, (double) std::abs (L[i]));
        runSeq (neutral, { { 5 * blk, ParamID::abMatch, 1 }, { 6 * blk, ParamID::bypass, 1 }, { 7 * blk, ParamID::bypass, 0 } }, 8 * blk, L, R, la, true);
        const size_t sw = (size_t) (6 * blk * bs + guardLat), sw2 = (size_t) (7 * blk * bs + guardLat);   // where the switch is heard
        double jumpM = 0; for (size_t i = sw - 4; i < sw + 4; ++i) jumpM = std::max (jumpM, std::abs (L[i] - L[i - 1]) / (0.5 * stepSine));
        for (size_t i = sw2 - 4; i < sw2 + 4; ++i) jumpM = std::max (jumpM, std::abs (L[i] - L[i - 1]) / (0.5 * stepSine));
        runSeq (neutral, { { 6 * blk, ParamID::bypass, 1 } }, 7 * blk, L, R, la, true);
        double jumpP = 0; for (size_t i = sw - 4; i < sw + 4; ++i) jumpP = std::max (jumpP, std::abs (L[i] - L[i - 1]) / (0.5 * stepSine));
        const bool okC = sMatch < 1.05 && std::abs (20 * std::log10 (lvlOn / 0.25) - 6.0) < 0.3 && jumpM < 1.1 && jumpP > 2.0;
        std::printf ("A/B match (c) MATCH toggled while bypassed: max step %.3f x sine slope (matched level %+.2f dB); Bypass toggled: "
                     "max step %.3f x with MATCH, %.2f x plain %s\n", sMatch, 20 * std::log10 (lvlOn / 0.25), jumpM, jumpP, okC ? "OK" : "FAIL");
        fails += okC ? 0 : 1;
        // latency unchanged by MATCH
        runSeq ([&] (auto& p) { setP (p, ParamID::abMatch, 1); }, {}, 1, L, R, la);
        const int latM = la; runSeq ([] (auto&) {}, {}, 1, L, R, la);
        std::printf ("A/B match: latency %d with MATCH = %d without %s\n", latM, la, latM == la ? "OK" : "FAIL"); fails += latM == la ? 0 : 1;
    }
    for (int mode : { 0, 1 })
    {
        double worst = 0;
        for (double f : { 80.0, 500.0, 1900.0, 2100.0, 6000.0, 12000.0 }) {
            run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::resolution, (float) mode); }, f, o, lat);
            worst = std::max (worst, std::abs (level (o, f) - 20 * std::log10 (0.25))); }
        std::printf ("%s neutral: latency %d, max level deviation %.3f dB %s\n", mode ? "multi   " : "standard", lat, worst, worst < 0.05 ? "OK" : "FAIL"); fails += worst < 0.05 ? 0 : 1;
    }
    run ([&] (auto& p) { setP (p, ParamID::cleanOn, 0); setP (p, ParamID::enhanceOn, 0); }, 700, o, lat);
    e = errVsDelayed (o, lat, 700); std::printf ("clean+enhance off: max err %.2e %s\n", e, e < 2e-3 ? "OK" : "FAIL"); fails += e < 2e-3 ? 0 : 1;
    for (int ag : { 0, 1 }) {   // shaper adds +~6 dB; auto gain must bring the output back to the input level
        run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0);
                             setP (p, ParamID::sp (1, "On").toRawUTF8(), 1); setP (p, ParamID::sp (1, "Curve").toRawUTF8(), 0);
                             setP (p, ParamID::sp (1, "Out").toRawUTF8(), 6); setP (p, ParamID::autoGain, (float) ag); }, 1000, o, lat);
        const double d = level (o, 1000) - 20 * std::log10 (0.25); const bool ok = ag ? std::abs (d) < 0.3 : std::abs (d - 6.0) < 0.3;
        std::printf ("shaper +6 dB, auto gain %s: output change %+.2f dB %s\n", ag ? "on " : "off", d, ok ? "OK" : "FAIL"); fails += ok ? 0 : 1; }
    run ([&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::monoAll, 1); }, 500, o, lat);
    { const double d = level (o, 500) - 20 * std::log10 (0.25); std::printf ("mono switch on mono input: %+.3f dB %s\n", d, std::abs (d) < 0.05 ? "OK" : "FAIL"); fails += std::abs (d) < 0.05 ? 0 : 1; }
    {   // M/S EQ: side low cut 200 Hz removes side bass at 60 Hz, mid untouched
        auto runLR = [&] (std::function<void (ClarityAudioProcessor&)> setup, double f, bool sideOnly) {
            ClarityAudioProcessor proc; proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs); setup (proc);
            juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; std::vector<float> L, R;
            for (int b = 0; b < 400; ++b) { for (int i = 0; i < bs; ++i) { float x = (float) (0.25 * std::sin (2 * M_PI * f * (b * bs + i) / sr)); buf.setSample (0, i, x); buf.setSample (1, i, sideOnly ? -x : x); }
                proc.processBlock (buf, midi); for (int i = 0; i < bs; ++i) { L.push_back (buf.getSample (0, i)); R.push_back (buf.getSample (1, i)); } }
            return std::make_pair (L, R); };
        auto cut = [&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::autoGain, 0); setP (p, ParamID::eq (1, "HpOn").toRawUTF8(), 1); setP (p, ParamID::eq (1, "LowCut").toRawUTF8(), 200.0f); };
        const double side = level (runLR (cut, 60, true).first, 60) - 20 * std::log10 (0.25);
        const double mid  = level (runLR (cut, 60, false).first, 60) - 20 * std::log10 (0.25);
        const bool ok = side < -30 && std::abs (mid) < 0.1;
        std::printf ("side low cut 200 Hz @60 Hz: side %.1f dB, mid %+.2f dB %s\n", side, mid, ok ? "OK" : "FAIL"); fails += ok ? 0 : 1;
        auto vol = [&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::autoGain, 0); setP (p, ParamID::sideVol, -6.0f); };
        const double sv = level (runLR (vol, 1000, true).first, 1000) - 20 * std::log10 (0.25);
        std::printf ("side volume -6 dB: %+.2f dB %s\n", sv, std::abs (sv + 6) < 0.1 ? "OK" : "FAIL"); fails += std::abs (sv + 6) < 0.1 ? 0 : 1;
        auto air = [&] (auto& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::autoGain, 0);
                                    setP (p, ParamID::airBand, 15.0f); setP (p, ParamID::airBandHz, 5); };
        const double a15 = level (runLR (air, 15000, false).first, 15000) - 20 * std::log10 (0.25);
        const double a1k = level (runLR (air, 1000, false).first, 1000) - 20 * std::log10 (0.25);
        std::printf ("air band 40 kHz +15 dB: 15 kHz %+.1f dB, 1 kHz %+.2f dB %s\n", a15, a1k, (a15 > 1.5 && std::abs (a1k) < 0.5) ? "OK" : "FAIL"); fails += (a15 > 1.5 && std::abs (a1k) < 0.5) ? 0 : 1;
        auto off = [&] (auto& p) { vol (p); setP (p, ParamID::stereoOn, 0); };
        const double so = level (runLR (off, 1000, true).first, 1000) - 20 * std::log10 (0.25);
        std::printf ("stereo section off (side vol -6 ignored): %+.2f dB %s\n", so, std::abs (so) < 0.05 ? "OK" : "FAIL"); fails += std::abs (so) < 0.05 ? 0 : 1;
    }
    {   // user preset round trip: save, change, reload, switch factory preset, reload again
        ClarityAudioProcessor p;
        setP (p, ParamID::sideVol, -7.0f); setP (p, ParamID::sp (2, "On").toRawUTF8(), 1);
        const auto testName = juce::String (L"Проверка пресета ") + juce::Uuid().toString();
        const bool saved = p.saveUserPreset (testName);
        setP (p, ParamID::sideVol, 3.0f); p.setCurrentProgram (1);
        const bool loaded = p.loadUserPreset (testName);
        const float sv = p.apvts.getRawParameterValue (ParamID::sideVol)->load();
        const float on = p.apvts.getRawParameterValue (ParamID::sp (2, "On"))->load();
        const bool listed = p.userPresetNames().contains (testName);
        const bool named = p.currentPresetName() == testName;
        juce::MemoryBlock mb; p.getStateInformation (mb); ClarityAudioProcessor q; q.setStateInformation (mb.getData(), (int) mb.getSize());
        const bool restored = q.currentPresetName() == testName;
        p.setCurrentProgram (2); const bool fac = p.currentPresetName() == p.getProgramName (2);
        const bool del = p.deleteUserPreset (testName) && ! p.userPresetNames().contains (testName);
        const bool ok = saved && loaded && std::abs (sv + 7) < 0.01 && on > 0.5f && listed && named && restored && fac && del;
        std::printf ("user preset save/load/delete: saved %d loaded %d sideVol %.1f on %.0f listed %d name %d host-restore %d factory %d delete %d %s\n",
                     saved, loaded, sv, on, listed, named, restored, fac, del, ok ? "OK" : "FAIL"); fails += ok ? 0 : 1;
    }
    {   // LIVE mode: low latency, still exact bypass, flat when neutral, EQ / air / shaper still work
        auto live = [&] (ClarityAudioProcessor& p) { setP (p, ParamID::liveMode, 1); p.prepareToPlay (sr, bs); };
        auto neutral = [&] (ClarityAudioProcessor& p) { setP (p, ParamID::strength, 0); setP (p, ParamID::resDepth, 0); setP (p, ParamID::knee, 0); setP (p, ParamID::autoGain, 0); };
        run ([&] (auto& p) { live (p); setP (p, ParamID::bypass, 1); }, 1000, o, lat);
        e = errVsDelayed (o, lat, 1000);
        const bool okB = e < 1e-6 && lat < (int) (0.020 * sr);   // LIVE incl. TRANSIENT look-ahead
        std::printf ("LIVE bypass: latency %d samples (%.1f ms), max err %.2e %s\n", lat, lat / sr * 1000, e, okB ? "OK" : "FAIL"); fails += okB ? 0 : 1;
        double worst = 0;
        for (double f : { 40.0, 80.0, 500.0, 2100.0, 6000.0, 12000.0, 18000.0 }) {
            run ([&] (auto& p) { live (p); neutral (p); }, f, o, lat);
            worst = std::max (worst, std::abs (level (o, f) - 20 * std::log10 (0.25))); }
        std::printf ("LIVE neutral: max level deviation %.3f dB %s\n", worst, worst < 0.1 ? "OK" : "FAIL"); fails += worst < 0.1 ? 0 : 1;
        // drive the shaper (all bands, linear-phase filter setting is forced to minimum phase) and the clipper
        run ([&] (auto& p) { live (p); neutral (p); setP (p, ParamID::xMode, 3);
                             for (int b = 0; b < 3; ++b) { setP (p, ParamID::sp (b, "On").toRawUTF8(), 1); setP (p, ParamID::sp (b, "Drive").toRawUTF8(), 12); }
                             setP (p, ParamID::clipOn, 1); }, 300, o, lat);
        bool finite = true; double pk = 0; for (float v : o) { finite = finite && std::isfinite (v); pk = std::max (pk, (double) std::abs (v)); }
        std::printf ("LIVE shaper driven: finite %d, peak %.2f %s\n", finite, pk, finite && pk < 2.0 ? "OK" : "FAIL"); fails += finite && pk < 2.0 ? 0 : 1;
        // switching from the host side: the processor re-prepares itself on the message thread
        ClarityAudioProcessor p; p.setPlayConfigDetails (2, 2, sr, bs); p.prepareToPlay (sr, bs);
        const int latStd = p.getLatencySamples();
        setP (p, ParamID::liveMode, 1);
        juce::AudioBuffer<float> buf (2, bs); buf.clear(); juce::MidiBuffer midi; p.processBlock (buf, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        const int latLive = p.getLatencySamples();
        setP (p, ParamID::liveMode, 0); p.processBlock (buf, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        const bool okS = latLive < (int) (0.020 * sr) && p.getLatencySamples() == latStd && p.isLivePrepared() == false;
        std::printf ("LIVE switch: latency %d (%.1f ms) -> %d (%.1f ms) -> %d %s\n", latStd, latStd / sr * 1000, latLive, latLive / sr * 1000,
                     p.getLatencySamples(), okS ? "OK" : "FAIL"); fails += okS ? 0 : 1;
    }
    {   // 1.4.0: TRANSIENT neutral by default, de-click preset stable, loudness meters measure IN and OUT
        ClarityAudioProcessor def; def.setPlayConfigDetails (2, 2, sr, bs); def.prepareToPlay (sr, bs);
        const int latDef = def.getLatencySamples();
        int presetIdx = -1;
        for (int i = 0; i < def.getNumPrograms(); ++i) if (def.getProgramName (i) == juce::String (L"Щелчки ИИ-вокала")) presetIdx = i;
        run ([&] (auto& p) { p.setCurrentProgram (presetIdx); }, 300, o, lat);
        bool finite = true; for (float v : o) finite = finite && std::isfinite (v);
        const bool okP = presetIdx >= 0 && finite && lat == latDef;
        std::printf ("AI Snap Fix preset: found %d, finite %d, latency %d (= default %d) %s\n", presetIdx >= 0, finite, lat, latDef, okP ? "OK" : "FAIL"); fails += okP ? 0 : 1;
        ClarityAudioProcessor p; p.setPlayConfigDetails (2, 2, sr, bs); p.prepareToPlay (sr, bs);
        setP (p, ParamID::input, -6.0f); setP (p, ParamID::output, 0.0f); setP (p, ParamID::autoGain, 0); setP (p, ParamID::ioLink, 0);
        setP (p, ParamID::bypass, 1);
        juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi;
        for (int b = 0; b < 600; ++b) { for (int i = 0; i < bs; ++i) { float x = (float) (0.25 * std::sin (2 * M_PI * 997 * (b * bs + i) / sr)); buf.setSample (0, i, x); buf.setSample (1, i, x); }
            p.processBlock (buf, midi); }
        // 0.25 = -12.04 dBFS, stereo 997 Hz -> -12.04 LUFS. Input meter sits after Volume In (bypass skips it: -12.04 too)
        const float li = p.inLoud.integrated(), lo = p.outLoud.integrated();
        const bool okL = std::abs (li + 12.04f) < 0.15f && std::abs (lo + 12.04f) < 0.15f && std::abs (p.outLoud.truePeakDb() + 12.04f) < 0.3f;
        std::printf ("loudness meters (bypass, -12 dBFS sine): in %.2f LUFS, out %.2f LUFS, TP %.2f dBTP %s\n", li, lo, p.outLoud.truePeakDb(), okL ? "OK" : "FAIL"); fails += okL ? 0 : 1;
    }
    {   // 1.5 migration: a 1.4 state with ASYM on and the full-band transient shaper -> harmonics "Both", attack/sustain on all bands
        ClarityAudioProcessor p;
        auto tree = p.apvts.copyState();
        for (const char* id : { "s1Harm", "s2Harm", "s3Harm", "s1TrAtk", "s2TrAtk", "s3TrAtk", "s1TrSus", "s2TrSus", "s3TrSus" })
            tree.removeChild (tree.getChildWithProperty ("id", id), nullptr);
        auto setT = [&tree] (const juce::String& id, float v) { tree.getChildWithProperty ("id", id).setProperty ("value", v, nullptr); };
        setT (ParamID::sp (1, "Asym"), 1.0f); setT (ParamID::tsOn, 1.0f); setT (ParamID::tsAttack, 0.4f); setT (ParamID::tsSustain, -0.2f);
        juce::MemoryBlock mb; p.copyXmlToBinary (*tree.createXml(), mb);
        ClarityAudioProcessor q; q.setStateInformation (mb.getData(), (int) mb.getSize());
        auto v = [&q] (const juce::String& id) { return q.apvts.getRawParameterValue (id)->load(); };
        const bool ok = juce::roundToInt (v ("s2Harm")) == 2 && juce::roundToInt (v ("s1Harm")) == 0
                     && std::abs (v ("s3TrAtk") - 0.4f) < 1e-4f && std::abs (v ("s1TrSus") + 0.2f) < 1e-4f && v (ParamID::tsOn) < 0.5f;
        std::printf ("1.4 -> 1.5 state migration (ASYM -> Both, transient shaper -> per band): %s\n", ok ? "OK" : "FAIL"); fails += ok ? 0 : 1;
    }
    {   // 1.0.3 hole fill: default 0, constant latency, finite, bit-exact again after switching it off (standard + multi resolution)
        auto runFill = [&] (int mode, std::function<float (int)> fillAt, std::vector<float>& out, int& latency) {
            ClarityAudioProcessor proc; proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs);
            setP (proc, ParamID::strength, 2.0f); setP (proc, ParamID::range, 24.0f); setP (proc, ParamID::resolution, (float) mode);
            setP (proc, ParamID::autoGain, 0);   // auto gain has a 1.5 s memory of the output level
            latency = proc.getLatencySamples(); juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; out.clear();
            std::mt19937 rng (21); std::normal_distribution<float> nd (0, 1);
            for (int b = 0; b < 500; ++b) {
                setP (proc, ParamID::holeFill, fillAt (b));
                for (int i = 0; i < bs; ++i) { const double t = (double) (b * bs + i) / sr;
                    const float am = (float) (0.5 + 0.5 * std::sin (2 * M_PI * 9 * t) * std::sin (2 * M_PI * 2.3 * t));
                    const float tone = 0.15f * (float) std::sin (2 * M_PI * 220 * t);
                    buf.setSample (0, i, tone + 0.05f * am * nd (rng) * (float) std::sin (2 * M_PI * 7000 * t));
                    buf.setSample (1, i, tone + 0.05f * am * nd (rng) * (float) std::sin (2 * M_PI * 7000 * t + 1)); }
                proc.processBlock (buf, midi); for (int i = 0; i < bs; ++i) { out.push_back (buf.getSample (0, i)); out.push_back (buf.getSample (1, i)); } } };
        bool def0 = false;
        { ClarityAudioProcessor q; def0 = q.apvts.getRawParameterValue (ParamID::holeFill)->load() == 0.0f; }
        bool ok = def0;
        for (int mode : { 0, 1 })
        {
            std::vector<float> o0, o1, oT; int l0 = 0, l1 = 0, lT = 0;
            runFill (mode, [] (int) { return 0.0f; }, o0, l0);
            runFill (mode, [] (int) { return 1.0f; }, o1, l1);
            runFill (mode, [] (int b) { return b >= 150 && b < 300 ? 1.0f : 0.0f; }, oT, lT);
            bool finite = true; double diff = 0, ref = 0;
            for (size_t i = 0; i < o1.size(); ++i) { finite = finite && std::isfinite (o1[i]) && std::isfinite (oT[i]);
                if (i > o1.size() / 2) { diff += (double) (o1[i] - o0[i]) * (o1[i] - o0[i]); ref += (double) o0[i] * o0[i]; } }
            // after switching off: the CLEAN output is bit-exact again (ClarityEngineTest [6c]); later stages with memory
            // (1 Hz DC removal) let the difference fade out: last second < -90 dBFS
            double tailDiff = 0; for (size_t i = oT.size() - (size_t) sr * 2; i < oT.size(); ++i) tailDiff = std::max (tailDiff, (double) std::abs (oT[i] - o0[i]));
            const bool back = tailDiff < 3e-5;
            bool before = true; for (size_t i = 0; i < (size_t) (150 * bs) * 2; ++i) before = before && oT[i] == o0[i];
            const double addDb = 10 * std::log10 (diff / ref + 1e-30);
            const bool okM = l0 == l1 && l0 == lT && finite && back && before && addDb > -60 && addDb < -10;
            std::printf ("hole fill (%s): default %s, latency %d = %d, finite %d, fill adds %.1f dB re output, "
                         "bit-exact before switching on %d, 2 s after switching off max diff %.1e %s\n", mode ? "multi" : "standard", def0 ? "0 %" : "NOT 0",
                         l1, l0, finite, addDb, before, tailDiff, okM ? "OK" : "FAIL");
            ok = ok && okM;
        }
        fails += ok ? 0 : 1;
    }
    {   // Auto oversampling: factor from the Nyquist target and the sample rate
        const bool ok = ClarityAudioProcessor::laneForTarget (3, 48000) == 2 && ClarityAudioProcessor::laneForTarget (3, 96000) == 1
                     && ClarityAudioProcessor::laneForTarget (3, 192000) == 0 && ClarityAudioProcessor::laneForTarget (2, 44100) == 1
                     && ClarityAudioProcessor::laneForTarget (2, 88200) == 0 && ClarityAudioProcessor::laneForTarget (1, 44100) == 0;
        std::printf ("Auto oversampling (96k: 4x@48k 2x@96k 1x@192k, 48k: 2x@44.1k 1x@88.2k): %s\n", ok ? "OK" : "FAIL"); fails += ok ? 0 : 1;
    }
    {   // 1.0.4: WIDTH moves only the room. Panned sources stay, mono sum and latency stay, 100 % is neutral
        auto runSt = [&] (int kind, float width, std::vector<float>& L, std::vector<float>& R, int& latency) {
            ClarityAudioProcessor proc; proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs);
            for (auto* id : { ParamID::strength, ParamID::resDepth, ParamID::knee, ParamID::autoGain }) setP (proc, id, 0);
            setP (proc, ParamID::width, width);
            latency = proc.getLatencySamples(); juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; L.clear(); R.clear();
            std::mt19937 rng (9); std::normal_distribution<float> nd (0, 0.05f);
            for (int b = 0; b < 400; ++b) {
                for (int i = 0; i < bs; ++i) { const float a = nd (rng), c = nd (rng);
                    buf.setSample (0, i, a); buf.setSample (1, i, kind == 0 ? 0.5f * a : kind == 1 ? 0.0f : c); }   // half left, hard left, diffuse
                proc.processBlock (buf, midi);
                for (int i = 0; i < bs; ++i) { L.push_back (buf.getSample (0, i)); R.push_back (buf.getSample (1, i)); } } };
        auto rmsDb = [] (const std::vector<float>& a, const std::vector<float>& b, float g) {   // a + g b, second half
            double e = 0; for (size_t i = a.size() / 2; i < a.size(); ++i) { const double v = a[i] + g * b[i]; e += v * v; }
            return 10 * std::log10 (e / (double) (a.size() / 2) + 1e-20); };
        std::vector<float> L0, R0, L1, R1; int l0 = 0, l1 = 0; bool ok = true;
        for (int kind = 0; kind < 3; ++kind)
        {
            runSt (kind, 1.0f, L0, R0, l0);
            for (float w : { 0.5f, 2.0f, 4.0f })
            {
                runSt (kind, w, L1, R1, l1);
                const double left = rmsDb (L1, R1, 0) - rmsDb (L0, R0, 0), side = rmsDb (L1, R1, -1) - rmsDb (L0, R0, -1);
                const double right = kind == 1 ? rmsDb (R1, L1, 0) - rmsDb (L1, R1, 0) : rmsDb (R1, L1, 0) - rmsDb (R0, L0, 0);
                double mono = 0; for (size_t i = 0; i < L1.size(); ++i) mono = std::max (mono, (double) std::abs ((L1[i] + R1[i]) - (L0[i] + R0[i])));
                const bool okW = l1 == l0 && mono < 1e-5
                    && (kind == 0 ? std::abs (left) < 0.2 && std::abs (right) < 0.2 : kind == 1 ? std::abs (left) < 0.2 && right < -30.0
                                                                                  : (w < 1 ? side < -2.0 : side > 2.0));
                std::printf ("width %3.0f %% %s: left %+.2f dB, right %+.2f dB%s, side %+.2f dB, mono sum diff %.1e, latency %d %s\n", w * 100,
                             kind == 0 ? "half left" : kind == 1 ? "hard left" : "diffuse  ", left, right, kind == 1 ? " (re left)" : "", side, mono, l1, okW ? "OK" : "FAIL");
                ok = ok && okW;
            }
        }
        // switching the width while audio runs: no clicks (largest sample step stays in the range of the steady signal)
        ClarityAudioProcessor p; p.setPlayConfigDetails (2, 2, sr, bs); p.prepareToPlay (sr, bs);
        for (auto* id : { ParamID::strength, ParamID::resDepth, ParamID::knee, ParamID::autoGain }) setP (p, id, 0);
        juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; double stepOn = 0, stepRef = 0; float last = 0;
        for (int b = 0; b < 400; ++b) {
            if (b >= 200) setP (p, ParamID::width, (b / 10) % 2 ? 4.0f : 0.0f);
            for (int i = 0; i < bs; ++i) { const double t = (double) (b * bs + i) / sr;
                buf.setSample (0, i, (float) (0.2 * std::sin (2 * M_PI * 220 * t))); buf.setSample (1, i, (float) (0.2 * std::sin (2 * M_PI * 331 * t))); }
            p.processBlock (buf, midi);
            for (int i = 0; i < bs; ++i) { const float v = buf.getSample (0, i); if (b > 100) { auto& m = b < 200 ? stepRef : stepOn; m = std::max (m, (double) std::abs (v - last)); } last = v; } }
        const bool okC = stepOn < 4.5 * stepRef;
        std::printf ("width switching: largest step %.4f (steady %.4f) %s\n", stepOn, stepRef, okC ? "OK" : "FAIL");
        fails += ok && okC ? 0 : 1;
    }
    {   // 1.0.4: LIVE has its own bass-mono filter (60 Hz, 12 dB/oct); old states keep their sound
        ClarityAudioProcessor p; p.setPlayConfigDetails (2, 2, sr, bs); p.prepareToPlay (sr, bs);
        const auto a = p.currentStereo(); setP (p, ParamID::liveMode, 1); p.prepareToPlay (sr, bs); const auto b = p.currentStereo();
        const bool okD = std::abs (a.monoHz - 120) < 0.6 && a.slope == 4 && std::abs (b.monoHz - 60) < 0.6 && b.slope == 2;
        auto load = [&] (float width, float live) {
            ClarityAudioProcessor o4; auto tree = o4.apvts.copyState();
            for (auto* id : { ParamID::monoHzLive, ParamID::monoSlopeLive }) tree.removeChild (tree.getChildWithProperty ("id", id), nullptr);
            auto setT = [&tree] (const char* id, float v) { tree.getChildWithProperty ("id", id).setProperty ("value", v, nullptr); };
            setT (ParamID::width, width); setT (ParamID::liveMode, live); setT (ParamID::monoHz, 150.0f); setT (ParamID::monoSlope, 2.0f);
            juce::MemoryBlock mb; o4.copyXmlToBinary (*tree.createXml(), mb);
            auto q = std::make_unique<ClarityAudioProcessor>(); q->setPlayConfigDetails (2, 2, sr, bs);
            q->setStateInformation (mb.getData(), (int) mb.getSize()); q->prepareToPlay (sr, bs); return q->currentStereo(); };
        const auto w1 = load (1.0f, 0), w2 = load (1.5f, 0), lv = load (1.0f, 1);
        const bool okM = std::abs (w1.monoHz - 150) < 0.6 && std::abs (w2.width - 1.5f) < 0.01f && std::abs (w2.monoHz - 150) < 0.6 && std::abs (lv.monoHz - 150) < 0.6 && lv.slope == 8;
        std::printf ("LIVE bass mono %.0f Hz slope %d (normal %.0f Hz slope %d) %s, 1.0.3 -> 1.0.4 migration %s\n", b.monoHz, (int) b.slope, a.monoHz, (int) a.slope,
                     okD ? "OK" : "FAIL", okM ? "OK" : "FAIL"); fails += okD && okM ? 0 : 1;
    }
    std::printf (fails ? "PROCESSOR TESTS FAILED\n" : "PROCESSOR TESTS PASSED\n");
    return fails;
}

// Added for Clearwave, 2027-01-01. Exercise the real JUCE hierarchy, including
// the hidden panels, without opening a window, file, or audio device.
static int russianEditorTest()
{
    auto proc = std::make_unique<ClarityAudioProcessor>();
    proc->setPlayConfigDetails (2, 2, 48000.0, 512);
    proc->prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> editor (proc->createEditor());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (150);
    int failures = 0, sliders = 0, buttons = 0, boxes = 0;
    auto check = [&] (const juce::String& text, const juce::String& where)
    {
        if (! text.containsAnyOf (juce::String (L"абвгдеёжзийклмнопрстуфхцчшщъыьэюяАБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ")))
        {
            std::fprintf (stderr, "Missing Russian text in %s [%s]\n", where.toRawUTF8(), text.toRawUTF8());
            ++failures;
        }
    };
    std::function<void (juce::Component&)> visit = [&] (juce::Component& c)
    {
        if (auto* slider = dynamic_cast<juce::Slider*> (&c))
        {
            ++sliders;
            check (slider->getTooltip(), "slider " + slider->getName());
            for (auto* child : slider->getChildren())
                if (auto* label = dynamic_cast<juce::Label*> (child))
                    check (label->getTooltip(), "slider value " + label->getText());
        }
        if (auto* button = dynamic_cast<juce::Button*> (&c))
        {
            ++buttons;
            const auto title = button->getButtonText();
            check (button->getTooltip(), "button " + title);
            if (title != "<" && title != ">") check (title, "button title");
        }
        if (auto* box = dynamic_cast<juce::ComboBox*> (&c))
        {
            ++boxes;
            check (box->getTooltip(), "combo " + box->getText());
        }
        for (auto* child : c.getChildren()) visit (*child);
    };
    visit (*editor);
    auto entered = [&] (const juce::String& id, const juce::String& text, float expected)
    {
        auto* p = proc->apvts.getParameter (id);
        if (! p || std::abs (p->convertFrom0to1 (p->getValueForText (text)) - expected) > 0.001f)
        {
            std::fprintf (stderr, "Input mismatch for %s [%s]\n", id.toRawUTF8(), text.toRawUTF8());
            ++failures;
        }
    };
    entered (ParamID::strength, L"20 %", 0.2f);
    entered (ParamID::mix, "55", 0.55f);
    entered (ParamID::bright, L"−1,5 дБ", -1.5f);
    entered (ParamID::xover (1), L"1,2 кГц", 1200.0f);
    entered (ParamID::xover (1), "1.2 kHz", 1200.0f);
    entered (ParamID::balance, L"Л 30", -0.3f);
    entered (ParamID::sp (0, "MS"), L"Края 50 %", -0.5f);
    entered (ParamID::sp (0, "TS"), L"Только Хвост", -1.0f);
    entered (ParamID::sp (0, "DynRatio"), "1:2,5", 2.5f);
    for (const auto& preset : ClarityAudioProcessor::presets()) check (preset.name, "factory preset");
    check (juce::translate ("Select All"), "editor context menu");
    std::printf ("sliders=%d buttons=%d lists=%d errors=%d\n", sliders, buttons, boxes, failures);
    return failures || ! sliders || ! buttons || ! boxes ? 1 : 0;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc > 1 && juce::String (argv[1]) == "--ru-test") return russianEditorTest();
    if (argc > 1 && juce::String (argv[1]) == "--proctest") return procTest();
    if (argc > 1 && juce::String (argv[1]) == "--params")   // TSV for the manual: name, range, default, unit text
    {
        ClarityAudioProcessor proc;
        for (auto* prm : proc.getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*> (prm))
            {
                const auto& nr = r->getNormalisableRange();
                juce::String range;
                if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (r)) range = c->choices.joinIntoString (" / ");
                else if (dynamic_cast<juce::AudioParameterBool*> (r)) range = "Off / On";
                else range = r->getText (0.0f, 32) + " ... " + r->getText (1.0f, 32);
                juce::ignoreUnused (nr);
                std::printf ("%s\t%s\t%s\t%s\n", r->getParameterID().toRawUTF8(), r->getName (64).toRawUTF8(),
                             range.toRawUTF8(), r->getText (r->getDefaultValue(), 32).toRawUTF8());
            }
        return 0;
    }
    if (argc > 2 && juce::String (argv[1]) == "--dump")   // raw float output of 6 s of test audio (bit-exact comparisons between builds)
    {
        ClarityAudioProcessor proc; const double sr = 48000; const int bs = 480;
        proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs);
        if (argc > 3) proc.setCurrentProgram (juce::String (argv[3]).getIntValue());
        juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; std::mt19937 rng (5); std::normal_distribution<float> nd (0, 1);
        juce::FileOutputStream os (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2])); os.setPosition (0); os.truncate();
        for (int b = 0; b < (int) (6 * sr / bs); ++b)
        {
            for (int i = 0; i < bs; ++i)
            {
                const double t = (double) (b * bs + i) / sr;
                const float tone = 0.15f * (float) std::sin (2 * M_PI * 220 * t) + 0.05f * (float) std::sin (2 * M_PI * 3150 * t);
                buf.setSample (0, i, tone + 0.03f * nd (rng) * (float) (0.5 + 0.5 * std::sin (2 * M_PI * 7 * t)));
                buf.setSample (1, i, tone + 0.03f * nd (rng));
            }
            proc.processBlock (buf, midi);
            for (int c = 0; c < 2; ++c) os.write (buf.getReadPointer (c), (size_t) bs * sizeof (float));
        }
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "--bench")
    {
        ClarityAudioProcessor proc; const double sr = 48000; const int bs = 256;
        proc.setPlayConfigDetails (2, 2, sr, bs); proc.prepareToPlay (sr, bs);
        if (argc > 2) proc.setCurrentProgram (juce::String (argv[2]).getIntValue());
        for (int i = 3; i < argc; ++i)   // further arguments: parameterID=value
            if (const auto kv = juce::StringArray::fromTokens (argv[i], "=", ""); kv.size() == 2)
                if (auto* prm = proc.apvts.getParameter (kv[0])) prm->setValueNotifyingHost (prm->convertTo0to1 (kv[1].getFloatValue()));
        juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi; juce::Random r;
        const int blocks = (int) (10 * sr / bs);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (int b = 0; b < blocks; ++b) { for (int c = 0; c < 2; ++c) for (int i = 0; i < bs; ++i) buf.setSample (c, i, r.nextFloat() * 0.2f - 0.1f); proc.processBlock (buf, midi); }
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        std::printf ("10 s audio processed in %.0f ms -> %.1f %% of one core\n", ms, ms / 100.0);
        return 0;
    }
    ClarityAudioProcessor proc;
    const double sr = 48000; const int bs = 512;
    proc.setPlayConfigDetails (2, 2, sr, bs);
    proc.prepareToPlay (sr, bs);
    if (argc > 2) proc.setCurrentProgram (juce::String (argv[2]).getIntValue());
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
    juce::AudioBuffer<float> buf (2, bs); juce::MidiBuffer midi;
    std::mt19937 rng (3); std::normal_distribution<float> nd (0, 1);
    double t = 0;
    for (int blk = 0; blk < 200; ++blk)
    {
        for (int i = 0; i < bs; ++i, t += 1.0 / sr)
        {
            float s = 0.12f * (float) std::sin (2 * M_PI * 220 * t) + 0.08f * (float) std::sin (2 * M_PI * 330 * t)
                    + 0.04f * (float) std::sin (2 * M_PI * 3150 * t)
                    + 0.03f * nd (rng) * (float) (0.5 + 0.5 * std::sin (2 * M_PI * 11 * t)) * (float) std::sin (2 * M_PI * 8000 * t)
                    + 0.01f * nd (rng);
            buf.setSample (0, i, s); buf.setSample (1, i, s);
        }
        proc.processBlock (buf, midi);
        if (blk % 6 == 0) juce::MessageManager::getInstance()->runDispatchLoopUntil (35);
    }
    if (argc > 3)
    {
        std::function<juce::Component* (juce::Component*, const juce::String&)> find = [&] (juce::Component* c, const juce::String& id) -> juce::Component* {
            if (c->getComponentID() == id) return c;
            for (auto* ch : c->getChildren()) if (auto* r = find (ch, id)) return r;
            return nullptr; };
        // several buttons: "tabShaper,subSat" (clicked in order)
        for (auto& id : juce::StringArray::fromTokens (argv[3], ",", ""))
            if (auto* b = dynamic_cast<juce::Button*> (find (ed.get(), id))) b->triggerClick();
    }
    if (argc > 4) ed->setSize (juce::String (argv[4]).getIntValue(), juce::roundToInt (juce::String (argv[4]).getIntValue() * 740.0f / 1060.0f));
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f);
    juce::File out (argc > 1 ? argv[1] : "/tmp/clarity.png");
    out.deleteFile();
    juce::FileOutputStream os (out);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::printf ("wrote %s %dx%d\n", out.getFullPathName().toRawUTF8(), img.getWidth(), img.getHeight());
    ed.reset();
    return 0;
}
