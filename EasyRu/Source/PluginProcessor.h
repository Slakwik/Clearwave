#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "SpectralEngine.h"
#include "CharacterChain.h"
#include "DelayLine.h"
#include "Analyzer.h"
#include "StereoTools.h"
#include "Loudness.h"
#include "TruePeakGuard.h"
#include "TransientStage.h"

namespace ParamID
{
    inline constexpr const char* strength   = "strength";
    inline constexpr const char* detail     = "detail";
    inline constexpr const char* attack     = "attack";
    inline constexpr const char* release    = "release";
    inline constexpr const char* bright     = "bright";
    inline constexpr const char* harmonic   = "harmonic";
    inline constexpr const char* percussive = "percussive";
    inline constexpr const char* knee       = "knee";
    inline constexpr const char* transient  = "transient";
    inline constexpr const char* resDepth   = "resDepth";
    inline constexpr const char* resSel     = "resSelectivity";
    inline constexpr const char* resThr     = "resThreshold";
    inline constexpr const char* range      = "range";
    inline constexpr const char* mix        = "mix";
    inline constexpr const char* output     = "output";
    inline constexpr const char* input      = "input";
    inline constexpr const char* ioLink     = "ioLink";
    inline constexpr const char* delta      = "delta";
    inline constexpr const char* bypass     = "bypass";
    inline constexpr const char* sub        = "sub";
    inline constexpr const char* subNote    = "subNote";
    inline constexpr const char* lowHarm    = "lowHarm";
    inline constexpr const char* midHarm    = "midHarm";
    inline constexpr const char* highHarm   = "highHarm";
    inline constexpr const char* air        = "air";
    inline constexpr const char* cleanOn    = "cleanOn";
    inline constexpr const char* enhanceOn  = "enhanceOn";
    inline constexpr const char* motionOn   = "motionOn";
    inline constexpr const char* satOn      = "satOn";
    inline constexpr const char* resolution = "resolution";
    inline constexpr const char* osLive     = "osLive";
    inline constexpr const char* osRender   = "osRender";
    inline constexpr const char* xMode      = "xoverMode";
    inline constexpr const char* xMixHz     = "xoverMixHz";
    inline constexpr const char* xSlope     = "xoverSlope";
    inline constexpr const char* clipOn     = "clipOn";
    inline constexpr const char* clipMode   = "clipMode";
    inline constexpr const char* clipCeil   = "clipCeiling";
    inline constexpr const char* clipLook   = "clipLookahead";
    inline constexpr const char* autoGain   = "autoGain";
    inline constexpr const char* monoAmt    = "monoBelow";
    inline constexpr const char* monoHz     = "monoFreq";
    inline constexpr const char* monoSlope  = "monoSlope";
    inline constexpr const char* width      = "widthAbove";
    inline constexpr const char* monoHzLive    = "monoHzLive";      // 1.0.4: LIVE has its own bass-mono filter values
    inline constexpr const char* monoSlopeLive = "monoSlopeLive";
    inline constexpr const char* monoAll    = "monoAll";
    inline constexpr const char* audition   = "bassAudition";
    inline constexpr const char* balance    = "balance";
    inline constexpr const char* midVol     = "midVolume";
    inline constexpr const char* sideVol    = "sideVolume";
    inline constexpr const char* stereoOn   = "stereoOn";
    inline constexpr const char* masking    = "cleanMasking";   // added in 1.2.0
    inline constexpr const char* liveMode   = "liveMode";       // added in 1.3.0
    // added in 1.4.0 (TRANSIENT tab); defaults keep existing projects bit-identical
    inline constexpr const char* declickOn   = "declickOn";
    inline constexpr const char* declickAmt  = "declickAmount";
    inline constexpr const char* declickSens = "declickSens";
    inline constexpr const char* tsOn        = "tsOn";
    inline constexpr const char* tsAttack    = "tsAttack";
    inline constexpr const char* tsSustain   = "tsSustain";
    // added in EasyAudio 1.0.2: level-matched A/B (bypass follows the loudness of the processed output), default off
    inline constexpr const char* abMatch    = "abMatch";
    // added in EasyAudio 1.0.3: CLEAN hole fill (matched noise into strongly reduced bins), default 0 = bit-exact 1.0.2 sound
    inline constexpr const char* holeFill   = "cleanHoleFill";
    inline constexpr const char* airBand    = "airBandGain";
    inline constexpr const char* airBandHz  = "airBandFreq";
    // Mid/Side EQ: ch 0 = mid, 1 = side; what = HpOn, LowCut, BellOn, BellFreq, BellGain, BellQ, LpOn, HighCut
    inline juce::String eq (int ch, const char* what) { return juce::String (ch == 0 ? "eqMid" : "eqSide") + what; }
    inline constexpr const char* motionRate = "motionRate";
    inline juce::String xover (int i)  { return "xover" + juce::String (i + 1); }
    inline juce::String bMotion (int b) { return "b" + juce::String (b + 1) + "Motion"; }
    inline juce::String bSpread (int b) { return "b" + juce::String (b + 1) + "Spread"; }
    inline juce::String bLean (int b)   { return "b" + juce::String (b + 1) + "Lean"; }
    inline juce::String bOn (int b)     { return "b" + juce::String (b + 1) + "On"; }
    inline juce::String shX (int i)     { return "shXover" + juce::String (i + 1); }
    inline juce::String sp (int b, const char* what) { return "s" + juce::String (b + 1) + what; }   // shaper band param
    inline juce::String bLevel (int b)  { return "b" + juce::String (b + 1) + "Level"; }
    inline juce::String nodeFreq (int i) { return "node" + juce::String (i + 1) + "Freq"; }
    inline juce::String nodeAmt  (int i) { return "node" + juce::String (i + 1) + "Amt"; }
}

struct Preset
{
    juce::String name;
    std::vector<std::pair<juce::String, float>> values;   // real (unnormalised) values
};

class ClarityAudioProcessor : public juce::AudioProcessor,
                              private juce::AsyncUpdater
{
public:
    ClarityAudioProcessor();
    ~ClarityAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "EasyAudio"; }
    bool acceptsMidi() const override  { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override { return currentPreset; }
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;
    // GUI access (thread-safe reads of display data)
    float reductionAt (float hz) const noexcept;
    float maxReductionDb() const noexcept;
    int   displayVersion() const noexcept;
    clarity::AnalyzerCapture& getCapture() noexcept { return capture; }

    struct LevelMeter
    {
        std::array<std::atomic<float>, 2> peak {}, rms {};
        void measure (const juce::AudioBuffer<float>& b, int nch, int n) noexcept
        {
            for (int c = 0; c < 2; ++c)
            {
                const int src = std::min (c, nch - 1);
                const float pk = b.getMagnitude (src, 0, n), r = b.getRMSLevel (src, 0, n);
                // keep the loudest value until the GUI collects it
                if (pk > peak[(size_t) c].load()) peak[(size_t) c].store (pk);
                if (r  > rms[(size_t) c].load())  rms[(size_t) c].store (r);
            }
        }
        std::array<float, 2> takePeak() noexcept { return { peak[0].exchange (0.0f), peak[1].exchange (0.0f) }; }
        std::array<float, 2> takeRms()  noexcept { return { rms[0].exchange (0.0f),  rms[1].exchange (0.0f) }; }
    };
    LevelMeter inMeter, outMeter;
    clarity::EngineParams currentParams() const;
    clarity::EnhanceParams currentEnhance() const;
    clarity::MotionParams currentMotion() const;
    clarity::ShaperParams currentShaper() const;
    clarity::StereoParams currentStereo() const;
    clarity::TransientParams currentTransient() const;
    // 1.4.0: loudness (BS.1770) of the input (after Volume In) and of the output
    clarity::LoudnessMeter inLoud, outLoud;
    void resetLoudness() noexcept { inLoud.requestReset(); outLoud.requestReset(); }
    int declickCount() const noexcept { return transStage.clicksFound(); }
    int transientLatency() const noexcept { return transStage.getLatencySamples(); }
    float autoGainDb() const noexcept { return agShownDb.load(); }
    // 1.0.2 A/B match: gain (dB) applied to the bypassed signal right now (0 when not matching),
    // and the measured offset (processed minus dry loudness) that Bypass + MATCH will use
    float abAppliedDb() const noexcept { return abShownDb.load(); }
    float abOffsetDb() const noexcept { return abOffsetShown.load(); }
    static constexpr float abMaxDb = 12.0f, abGateLufs = -60.0f;
    clarity::CharacterChain& getChain() noexcept { return chain; }
    float suggestedLookMs() const noexcept { return chain.getSuggestedLookMs(); }
    float takeShaperDynDb (int band) noexcept { return chain.takeShaperDynDb (band); }
    // 1.5: oversampling lane for a target Nyquist (0 = manual lane), clamped to 1x..8x
    static int laneForTarget (int target, double sampleRate) noexcept;
    static void migrateState (juce::ValueTree& tree);
    bool isRenderingOffline() const noexcept { return renderingNow.load(); }
    // LIVE: low-latency configuration (short CLEAN window, no oversampling, minimum-phase
    // filters) for tracking and live use. Switching re-prepares the DSP and reports the new latency.
    bool isLivePrepared() const noexcept { return livePrepared.load(); }

    static const std::vector<Preset>& presets();

    // user presets: one XML file per preset in Documents/EasyAudio Presets (shared by all hosts;
    // presets from the old "Clarity-XL Presets" folder are copied over once, the old folder is kept)
    static juce::File userPresetDir();
    juce::StringArray userPresetNames() const;
    bool saveUserPreset (const juce::String& name);
    bool loadUserPreset (const juce::String& name);
    bool deleteUserPreset (const juce::String& name);
    juce::String currentPresetName() const;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void handleAsyncUpdate() override;        // LIVE switched: re-prepare on the message thread
    std::atomic<bool> livePrepared { false };
    // Standard: one STFT (2048 @ 48k). Multi: 4096 below 2 kHz + 1024 above (less pre-echo on
    // highs/transients, finer bass resolution). Latency is constant (the 4096 engine) in both modes.
    clarity::SpectralEngine engine, engineLow, engineHigh;
    clarity::DelayLine padStd, padHigh, dryDelay, dryTotal;
    clarity::TruePeakGuard tpGuard;   // 1.5.9: true-peak OUT CLIP ceiling at the very end
    clarity::BandSplitter split2k;            // fixed Multi-resolution split: linear phase, gentle slope
    // auto gain (output level follows the input level) + output DC removal
    double agRef = 0.0, agOut = 0.0; long long agCount = 0; float agGain = 1.0f; std::atomic<float> agShownDb { 0.0f };
    std::array<float, 2> dcX {}, dcY {};
    // 1.0.2 A/B match: short-term loudness (3 s, BS.1770) of the latency-aligned dry and of the processed output.
    // The dry is measured all the time; the processed output only while it is really heard (not bypass, not delta),
    // and the offset is only taken once its 3 s window holds processed audio only. Bypass holds the last offset.
    clarity::LoudnessMeter abDryLoud, abWetLoud;
    float abOffset = 0.0f;                     // dB, processed minus dry (held while bypassed)
    float abGain = 1.0f;                       // smoothed linear gain on the bypassed signal (exactly 1 when idle)
    long long abWetRun = 0;                    // samples the processed output has been heard without a break
    std::atomic<float> abShownDb { 0.0f }, abOffsetShown { 0.0f };
    void applyAbMatch (juce::AudioBuffer<float>&, int nch, int n, bool bypass, bool wet);
    clarity::StereoTools stereo;               // Utility-style stereo + Mid/Side EQ + air band (linear phase)
    clarity::TransientStage transStage;        // 1.4.0: de-click + transient shaper (after CLEAN, constant latency)
    // CLEAN switched back on: engines restart, dry until filled, then a short crossfade
    bool cleanWasOn = true; int cleanFade = 1 << 30; static constexpr int fadeLen = 1024;
    int cleanWarmup() const noexcept { return livePrepared.load() ? engine.getLatencySamples()
                                                                  : engineLow.getLatencySamples() + split2k.getLatency(); }
    // processing stages (in signal order)
    void processClean (juce::AudioBuffer<float>&, int nch, int n, const clarity::EngineParams&, bool cleanOn);
    void removeDc (juce::AudioBuffer<float>&, int nch, int n);
    void processStereo (juce::AudioBuffer<float>&, int nch, int n, bool apply);
    void applyAutoGain (juce::AudioBuffer<float>&, int nch, int n, float inDb);
    juce::AudioBuffer<float> lowBuf, highBuf, dryBuf, dryTotalBuf;
    std::atomic<int> activeMode { 0 };
    clarity::AnalyzerCapture capture;
    clarity::CharacterChain chain;
    std::atomic<bool> renderingNow { false };
    int currentPreset = 0;
    juce::String currentUserPreset;           // non-empty while a user preset is active
    int preparedChannels = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ClarityAudioProcessor)
};
