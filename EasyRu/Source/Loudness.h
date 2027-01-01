#pragma once
// ITU-R BS.1770-4 / EBU R128 loudness meter (momentary, short-term, integrated) plus
// true peak (4x polyphase oversampling, BS.1770 Annex 2 style). Measurement only:
// process() runs on the audio thread, results are published through atomics.

#include <algorithm>
#include <array>
#include <cstddef>
#include <atomic>
#include <vector>

namespace clarity
{

class LoudnessMeter
{
public:
    // shortTermOnly (1.0.2, A/B match): skips the true peak and the integrated histogram (cheaper)
    void prepare (double sampleRate, int numChannels, bool shortTermOnly = false);
    // L may not be null; R may be null (mono). Counts each channel with weight 1.
    void process (const float* L, const float* R, int n) noexcept;
    void requestReset() noexcept { resetRequested.store (true); }

    // LUFS; -INFINITY-like (-200) until enough audio was measured
    float momentary()  const noexcept { return mLufs.load(); }
    float shortTerm()  const noexcept { return sLufs.load(); }
    float integrated() const noexcept { return iLufs.load(); }
    float truePeakDb() const noexcept { return tpDb.load(); }   // max since reset (dBTP)

    static constexpr float silent = -200.0f;

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double run (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
    void clear() noexcept;
    void endOfHop() noexcept;
    float truePeakSample (int ch, float x) noexcept;

    double sr = 48000.0;
    int nch = 2, hopLen = 4800, hopPos = 0;
    std::array<std::array<Biquad, 2>, 2> kw {};     // [channel][stage]
    double hopSum = 0.0;                            // sum of K-weighted squares (all channels) in this 100 ms hop
    std::array<double, 30> hops {};                 // last 3 s of 100 ms sums
    int hopCount = 0;
    bool stOnly = false;

    // integrated: histogram of 400 ms block loudness, 0.05 dB bins from -70 LUFS
    static constexpr int histBins = 1700;
    static constexpr float histLo = -70.0f, histStep = 0.05f;
    std::vector<double> histEnergy = std::vector<double> (histBins, 0.0);
    std::vector<int> histCount = std::vector<int> (histBins, 0);

    // true peak
    static constexpr int tpPhases = 4, tpTaps = 16;   // taps per phase
    std::array<std::array<float, tpTaps>, tpPhases> tpCoef {};
    std::array<std::array<float, 2 * tpTaps>, 2> tpHist {};
    std::array<int, 2> tpPos {};
    float tpMax = 0.0f;

    std::atomic<bool> resetRequested { false };
    std::atomic<float> mLufs { silent }, sLufs { silent }, iLufs { silent }, tpDb { silent };
};

} // namespace clarity
