// Prints where the plugin's latency comes from, and oversampling filter options (dev tool).
#include <juce_dsp/juce_dsp.h>
#include "SpectralEngine.h"
#include "CharacterChain.h"
#include "StereoTools.h"
#include "Crossover.h"
#include "TransientStage.h"
#include <cstdio>

int main()
{
    const double sr = 48000; const int bs = 512;
    auto ms = [sr] (double s) { return s / sr * 1000.0; };
    for (int f = 1; f <= 3; ++f)
        for (auto t : { juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR })
            for (bool maxQ : { true, false })
            {
                juce::dsp::Oversampling<float> os (2, (size_t) f, t, maxQ, true); os.initProcessing (bs);
                std::printf ("OS %dx %-4s maxQuality %d: latency %.2f samples (%.2f ms)\n", 1 << f, t == juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple ? "FIR" : "IIR",
                             (int) maxQ, os.getLatencyInSamples(), ms (os.getLatencyInSamples()));
            }
    clarity::SpectralEngine e0, eLow, eHigh; e0.prepare (sr, bs, 2, 0); eLow.prepare (sr, bs, 2, 1); eHigh.prepare (sr, bs, 2, -1);
    clarity::SpectralEngine eLive; eLive.prepare (sr, bs, 2, -2);
    clarity::BandSplitter s2k; s2k.prepare (sr, 2, 1, 256, 64);
    clarity::BandSplitter::Config c; c.mode = clarity::XoverMode::Linear; c.slope = 2; c.hz[0] = 2000.0f; s2k.setConfig (c);
    std::printf ("CLEAN std %d, low %d, high %d, live %d, split2k %d -> CLEAN total %d (%.1f ms)\n", e0.getLatencySamples(), eLow.getLatencySamples(),
                 eHigh.getLatencySamples(), eLive.getLatencySamples(), s2k.getLatency(), eLow.getLatencySamples() + s2k.getLatency(), ms (eLow.getLatencySamples() + s2k.getLatency()));
    clarity::CharacterChain ch; ch.prepare (sr, bs, 2, false);
    clarity::CharacterChain chL; chL.prepare (sr, bs, 2, true);
    std::printf ("Chain %d (%.1f ms), live %d (%.1f ms)\n", ch.getLatencySamples(), ms (ch.getLatencySamples()), chL.getLatencySamples(), ms (chL.getLatencySamples()));
    clarity::StereoTools st; st.prepare (sr, bs, 2 * clarity::CharacterChain::firLengthFor (sr), 256, false);
    clarity::StereoTools stL; stL.prepare (sr, bs, 2 * clarity::CharacterChain::firLengthFor (sr), 64, true);
    std::printf ("Stereo %d (%.1f ms), live %d (%.1f ms)\n", st.getLatency(), ms (st.getLatency()), stL.getLatency(), ms (stL.getLatency()));
    clarity::TransientStage tr; tr.prepare (sr, 2);
    std::printf ("Transient %d (%.1f ms)\n", tr.getLatencySamples(), ms (tr.getLatencySamples()));
}
