#pragma once
// Clarity-XL analyzer: lock-free capture on the audio thread, FFT on the GUI thread.
// 4-term Blackman-Harris window (-92 dB sidelobes), selectable block size, fractional-octave
// smoothing with interpolation, slope, exponential averaging and max hold (SPAN-style).

#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <vector>

namespace clarity
{

// Audio thread: push pre (input) and post (output) stereo samples.
class AnalyzerCapture
{
public:
    static constexpr int ringSize = 1 << 16;   // 65536 >= largest FFT (32768)
    void push (int source, const float* L, const float* R, int n) noexcept;   // source 0 = in, 1 = out
    // GUI thread: copy the newest n samples of one source / channel mode
    // mode: 0 = Mid, 1 = Side, 2 = Left, 3 = Right
    void read (int source, int mode, float* dest, int n) const noexcept;
    // samples written so far (monotonic), and an L/R read from an absolute sample index
    long long totalWritten (int source) const noexcept { return total[(size_t) source].load (std::memory_order_acquire); }
    void readStereoAt (int source, long long start, float* L, float* R, int n) const noexcept;
    double sampleRate = 44100.0;

private:
    std::array<std::array<std::vector<float>, 2>, 2> ring { { { std::vector<float> (ringSize), std::vector<float> (ringSize) },
                                                             { std::vector<float> (ringSize), std::vector<float> (ringSize) } } };
    std::array<std::atomic<int>, 2> writePos {};
    std::array<std::atomic<long long>, 2> total {};
};

// "AI check": long-term measurements of typical AI-music artefacts (measurement only).
//   shimmer    share of 6-14 kHz energy in the total (pro masters ~1-3 %, AI 5-7 %)
//   fog        spectral flatness 400 Hz - 2 kHz (music 0.15-0.35, AI 0.45-0.65)
//   bassSM     side/mid energy below 200 Hz (pro 0.01-0.03, AI 0.05-0.15)
//   sideMidDb  side/mid energy overall in dB (typical -2..-7 dB, Suno mixes -11..-14 dB)
// Accumulates over everything since reset; only new audio is analysed (4096-sample frames).
class AiCheck
{
public:
    enum class Rating { none, good, warn, bad };
    struct Result
    {
        float shimmerPct = 0.0f, fog = 0.0f, bassSM = 0.0f, sideMidDb = -100.0f;
        Rating shimmer = Rating::none, fogR = Rating::none, bass = Rating::none, sideMid = Rating::none;
        bool mono = false;
        double seconds = 0.0;
    };
    AiCheck();
    void reset();
    // analyse all audio captured since the last call; returns true if the result changed
    bool update (const AnalyzerCapture& cap, int source);
    const Result& result() const noexcept { return res; }
    // offline use (tests): analyse a stereo buffer directly
    void analyse (const float* L, const float* R, int n, double sampleRate);

    static Rating rateShimmer (float pct)  { return pct < 4.0f ? Rating::good : (pct < 5.0f ? Rating::warn : Rating::bad); }
    static Rating rateFog (float f)        { return f < 0.35f ? Rating::good : (f < 0.45f ? Rating::warn : Rating::bad); }
    static Rating rateBass (float r)       { return r < 0.03f ? Rating::good : (r < 0.05f ? Rating::warn : Rating::bad); }
    static Rating rateSideMid (float db)   { return db > -8.0f ? Rating::good : (db > -10.5f ? Rating::warn : Rating::bad); }

private:
    static constexpr int order = 12, fftSize = 1 << order;
    void frame (const float* L, const float* R, double sampleRate);
    void finish();
    juce::dsp::FFT fft { order };
    std::vector<float> window, bm, bs, fl, fr;
    long long readPos = -1;
    double eTotal = 0.0, eShimmer = 0.0, eBassM = 0.0, eBassS = 0.0, eMid = 0.0, eSide = 0.0, fogSum = 0.0;
    long long fogFrames = 0, frames = 0;
    double frameSeconds = 0.0;
    Result res;
};

struct SpectrumSettings
{
    int   fftOrder = 13;        // 12..15 -> 4096..32768
    float smoothOct = 1.0f / 6.0f;   // 0 = off
    float slopeDb = 4.5f;       // dB per octave, pivot 1 kHz
    float avgMs = 300.0f;       // exponential averaging time
    int   channelMode = 0;      // Mid, Side, Left, Right
};

// GUI thread: turns captured audio into a display curve on a log-frequency grid.
class SpectrumComputer
{
public:
    explicit SpectrumComputer (int numPoints = 512, float minHz = 20.0f, float maxHz = 20000.0f);
    // returns false if nothing new could be computed
    bool update (const AnalyzerCapture& cap, int source, const SpectrumSettings& s, float dtSeconds);
    const std::vector<float>& curveDb() const noexcept { return avg; }
    const std::vector<float>& holdDb()  const noexcept { return hold; }
    void resetHold() { std::fill (hold.begin(), hold.end(), -200.0f); }
    float hzAt (int i) const noexcept { return pointHz[(size_t) i]; }
    int size() const noexcept { return (int) pointHz.size(); }

private:
    void configure (int order);
    int order = 0, n = 0;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window, buf, power, prefix, pointHz, avg, hold;
    float windowSum = 1.0f;
    float minHz, maxHz;
};

} // namespace clarity
