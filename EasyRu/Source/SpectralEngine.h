#pragma once
// Clarity-XL spectral engine
// STFT with a linked stereo gain mask made of two parts. Since 1.5.0 the STFT uses an
// asymmetric analysis/synthesis window pair (Mauler & Martin, "A low delay, variable resolution,
// perfect reconstruction spectral analysis-synthesis system for speech enhancement", EUSIPCO 2007):
// the analysis window spans the full FFT (frequency resolution unchanged), the synthesis window
// only its last fftSize/2 samples, so the latency is fftSize/2 instead of fftSize. Hop fftSize/4.
//  1) Artifact reduction: HPSS-style split (median over time = harmonic,
//     median over frequency = percussive). Energy that is neither clearly
//     harmonic nor clearly percussive (shimmer, "watery" codec residue) is
//     attenuated, weighted by spectral flux ("Detail") and a band curve.
//  2) Resonance suppression: bins standing out of a smoothed spectral
//     envelope by more than a threshold are pulled down; persistent
//     (stationary) peaks are treated more strongly.
//  Hole fill (EngineParams::holeFill, EasyAudio 1.0.3): where bins are pulled down, a little
//  noise with the input's spectral envelope (1/6-octave and ~80 ms smoothed) and a random phase
//  rotation is added back, so strong cleaning leaves no "holes" (musical-noise gurgle). The fill
//  energy is capped at -12 dB of the (smoothed) removed energy per bin; 0 = not computed at all.
//  Optional masking (EngineParams::masking): the artifact reduction is limited to artifacts that
//  stick out of the masking threshold of the wanted (harmonic + percussive) signal, after the
//  Johnston model as used in noise-repellent / libspecbleach: 1-Bark bands, Schroeder spreading
//  function, tonality-dependent offset. Inaudible (masked) artifacts are left alone.
// Ideas inspired by Deshimmer (MIT, TheApeMachine); implementation is original.

#include "RealFft.h"
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

namespace clarity
{

struct EngineParams
{
    float strength      = 1.0f;   // 0..2   artifact reduction amount
    float detail        = 0.3f;   // 0..1   sensitivity to fast fluctuations
    float attackMs      = 5.0f;
    float releaseMs     = 150.0f;
    float brightDb      = 0.0f;   // -6..+6 high-shelf compensation (>6 kHz)
    float harmonicMargin   = 2.0f; // 1..5 HPSS margin
    float percussiveMargin = 2.0f; // 1..5
    float kneeDb        = 3.0f;   // 0..12 soft knee of reduction onset
    float transient     = 0.5f;   // 0..1 protect broadband onsets
    float resDepth      = 0.5f;   // 0..1
    float resSelectivity= 0.5f;   // 0..1 (higher = only narrow peaks)
    float resThresholdDb= 3.0f;   // 0..12
    float rangeDb       = 12.0f;  // max reduction 3..24
    float masking       = 0.0f;   // 0..1 psychoacoustic masking: only reduce artifacts that are audible
    float holeFill      = 0.0f;   // 0..1 (1.0.3) matched noise into the reduced bins; 0 = off (bit-exact)
    float mix           = 1.0f;   // 0..1
    float outputDb      = 0.0f;
    bool  delta         = false;
    bool  bypass        = false;
    std::array<float, 4> nodeHz  { 100.0f, 400.0f, 3000.0f, 9000.0f };
    std::array<float, 4> nodeAmt { -0.8f, -0.3f, 0.2f, 0.5f }; // -1..+1
};

// Visualisation snapshot, written by the audio thread, read by the GUI.
struct DisplayData
{
    static constexpr int maxBins = 4097;
    int numBins = 0;
    double sampleRate = 44100.0;
    std::array<float, maxBins> reductionDb {};  // positive = cut (dB)
    std::array<float, maxBins> spectrumDb  {};  // input level (dB)
};

class SpectralEngine
{
public:
    SpectralEngine();
    // linear interpolation of the current reduction (dB, positive = cut) at a frequency
    float reductionAt (float hz) const noexcept;

    // orderOffset: -1 = half window (better timing), +1 = double window (finer frequency)
    void prepare (double sampleRate, int maxBlockSize, int numChannels, int orderOffset = 0);
    int  getFftSize() const noexcept { return fftSize; }
    void reset();
    int  getLatencySamples() const noexcept { return synthLen; }

    // In-place processing; params are read once per block.
    void process (float* const* channels, int numChannels, int numSamples, const EngineParams& p);

    // GUI side
    const DisplayData& getDisplay (int& version) const noexcept;
    float getMaxReductionDb() const noexcept { return maxReductionDisplay.load(); }

    static float bandWeight (float hz, const EngineParams& p) noexcept;

private:
    void buildWindows();
    void processFrame (const EngineParams& p);
    void computeGains (const EngineParams& p);
    void computeAudibility (float mH2, float mP2);   // fills `audible` (0 = masked .. 1 = clearly audible) per bin
    void addHoleFill (int c, float amount);           // 1.0.3: overlap-adds the fill noise of channel c to outFifo

public:
    static constexpr float holeFillCapDb = -12.0f;   // fill energy <= this, relative to the smoothed removed energy
    static constexpr float holeFillSmoothMs = 80.0f; // temporal smoothing of the fill envelope
private:

    double sr = 44100.0;
    int fftOrder = 11, fftSize = 2048, hop = 512, numBins = 1025;
    int numCh = 2;

    std::unique_ptr<RealFft> fft;
    std::vector<float> anaWin, synWin;               // asymmetric pair, anaWin * synWin = Hann(synthLen) at the frame end
    int synthLen = 1024;                             // = latency
    float magNorm = 1.0f;                            // full-scale sine -> 0 dB with the analysis window

    std::vector<std::vector<float>> inFifo, outFifo;
    std::vector<std::vector<float>> fftBuf;          // per channel, 2*fftSize
    int fifoPos = 0, hopCounter = 0;

    // analysis state (linked stereo)
    std::vector<float> mag, magDb, prevMagDb;
    static constexpr int histLen = 9;
    std::vector<std::vector<float>> magHist;         // [histLen][numBins]
    int histPos = 0;
    std::vector<float> harm, perc, envDb, persist, redSmooth, gains, binHz;
    std::vector<float> prefix;                        // prefix sum helper

    // masking model (Bark bands)
    static constexpr int maxBands = 28;
    int numBands = 1;
    std::vector<int> binBand;                         // band index per bin
    std::vector<float> binBark;                       // Bark position per bin
    std::array<float, maxBands> bandBins {};          // bins per band
    std::array<std::array<float, maxBands>, maxBands> spread {};   // [maskee][masker], linear power
    std::vector<float> audible;                       // per bin, 0..1
    std::vector<float> scratch;

    // hole fill (1.0.3)
    bool fillActive = false;
    std::vector<std::vector<float>> fillEnv, fillRem;  // per channel: time-smoothed, 1/6-oct smoothed input / removed power
    std::vector<float> fillPow, fillRemPow;           // per bin scratch (current frame, before smoothing)
    std::vector<double> fillPrefix, fillPrefix2;
    std::vector<int> fillLo, fillHi;                  // 1/6-octave smoothing range per bin
    std::vector<float> fillWin;                       // power-complementary sine window over the last synthLen samples, calibrated
    std::vector<float> fillSpec;                      // 2*fftSize, the fill spectrum / time signal
    std::vector<float> fillD;                         // 1 - reduction gain per bin (this frame)
    std::vector<float> redDb;                         // final reduction per bin (dB, positive = cut), without the shelf
    std::vector<uint16_t> fillPhase;                  // random rotation per bin (index into the table), shared by the channels
    std::array<float, 1024> phCos {}, phSin {};
    uint32_t rngState = 0x9E3779B9u;

    // display
    DisplayData display[2];
    std::atomic<int> displayIdx { 0 };
    std::atomic<int> displayVersion { 0 };
    std::atomic<float> maxReductionDisplay { 0.0f };
};

} // namespace clarity
