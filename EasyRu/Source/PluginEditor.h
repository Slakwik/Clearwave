// EasyAudio 1.0.4 by lichess12345, GNU AGPL-3.0.
// Modified for Clearwave on 2027-01-01. Russian UI, tooltips and layout.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "PluginProcessor.h"

namespace ClarityColours
{
    const juce::Colour bg        { 0xff0c1015 };
    const juce::Colour panel     { 0xff131922 };
    const juce::Colour panelLine { 0xff222b38 };
    const juce::Colour grid      { 0xff1c2430 };
    const juce::Colour text      { 0xffd7dee8 };
    const juce::Colour textDim   { 0xff7b8797 };
    const juce::Colour accent    { 0xff36d6c8 };   // teal
    const juce::Colour accent2   { 0xff8f7bff };   // violet
    const juce::Colour warn      { 0xffff6b81 };
}

class ClarityLookAndFeel : public juce::LookAndFeel_V4
{
public:
    ClarityLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float min, float max,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool over, bool down) override;
    juce::Font getLabelFont (juce::Label&) override;
};

// Reduction display with draggable band-weight nodes
class ReductionGraph : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit ReductionGraph (ClarityAudioProcessor&);
    void visibilityChanged() override { if (isVisible()) startTimerHz (30); else stopTimer(); }
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override;
    float xForHz (float hz) const;
    float hzForX (float x) const;
    float yForRed (float db) const;
    float yForWeight (float factor) const;
    float weightForY (float y) const;
    juce::Point<float> nodePos (int i) const;
    int hitNode (juce::Point<float>) const;

    ClarityAudioProcessor& proc;
    juce::Rectangle<float> plot;
    static constexpr int numPts = 400;
    std::array<float, numPts> red {}, peak {};
    clarity::SpectrumComputer spectrum { 300 };
    clarity::SpectrumSettings specSettings;
    int lastVersion = -1;
    int dragNode = -1, hoverNode = -1;
    float shownMax = 0.0f;
    std::array<juce::Colour, 4> nodeColours { juce::Colour (0xffff6b81), juce::Colour (0xff36d6c8),
                                              juce::Colour (0xff5aa7ff), juce::Colour (0xffc77dff) };
};

// Input / output level meters (L/R, RMS bar + peak line, peak hold, clip)
class MeterStrip : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit MeterStrip (ClarityAudioProcessor& p) : proc (p) { startTimerHz (30); }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { holdDb = { -120.0f, -120.0f }; clip = { false, false }; repaint(); }

private:
    void timerCallback() override;
    struct Ch { float rmsDb = -120.0f, peakDb = -120.0f, holdDb = -120.0f; int holdAge = 0; };
    ClarityAudioProcessor& proc;
    std::array<std::array<Ch, 2>, 2> m {};       // [in/out][L/R]
    std::array<float, 2> holdDb { -120.0f, -120.0f };   // numeric max per group
    std::array<bool, 2> clip { false, false };
};

// SPAN-style analyzer view (input vs output, max hold, hover readout)
class AnalyzerView : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit AnalyzerView (ClarityAudioProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent& e) override;
    void mouseExit (const juce::MouseEvent&) override { mouse = { -1.0f, -1.0f }; hoverNode = -1; repaint(); }
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseDrag (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    void mouseDoubleClick (const juce::MouseEvent& e) override;
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override;
    void visibilityChanged() override { if (isVisible()) startTimerHz (30); else stopTimer(); }

private:
    void timerCallback() override;
    float xForHz (float hz) const;
    float hzForX (float x) const;
    float yForDb (float db) const;
    ClarityAudioProcessor& proc;
    clarity::SpectrumComputer inSpec { 600 }, outSpec { 600 }, inSide { 600 }, outSide { 600 };
    clarity::SpectrumSettings settings;
    juce::ComboBox blockBox, smoothBox, slopeBox, avgBox, chanBox, rangeBox;
    juce::Label blockL, smoothL, slopeL, avgL, chanL, rangeL;
    juce::ToggleButton showIn { L"Вход" }, showOut { L"Выход" }, showHold { L"Пики" };
    juce::Rectangle<float> plot;
    // Utility-style stereo section (linear phase)
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    struct K { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    K width, monoAmt, monoHz, balance;
    juce::ComboBox monoSlope; std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> monoSlopeAtt;
    juce::TextButton monoBtn { L"МОНО" }, auditionBtn { L"СОЛО БАСА" }, stereoOnBtn { L"ВКЛ" };
    std::unique_ptr<BA> monoAtt, audAtt, stereoOnAtt;
    void attachBassMono (bool live);                        // LIVE has its own bass-mono frequency and slope
    int  bassMonoLive = -1;
    bool stereoShownOn = true;
    void refreshStereoState();
    juce::Rectangle<int> stereoArea;
    K midVol, sideVol;
    // Mid/Side EQ nodes drawn on the spectrum: 0 high pass, 1 bell, 2 low pass
    juce::TextButton eqMidBtn { L"ЭКВ. ЦЕНТР" }, eqSideBtn { L"ЭКВ. КРАЯ" };
    int eqTarget = 0, dragNode = -1, hoverNode = -1;
    float yForGain (float db) const;
    float gainForY (float y) const;
    juce::Point<float> nodePos (int node) const;
    int hitNode (juce::Point<float>) const;
    static const char* nodeFreqId (int node);
    static const char* nodeGainId (int node);
    static const char* nodeOnId (int node);
    bool nodeOn (int node) const;
    void setNodeOn (int node, bool on);
    juce::Point<float> downPos; bool dragged = false;
    juce::Point<float> mouse { -1.0f, -1.0f };
    float topDb = 6.0f, bottomDb = -84.0f;
    double lastTime = 0.0;
    // 1.4.0: AI check + loudness strip (measurement only)
    clarity::AiCheck aiIn, aiOut;
    juce::TextButton aiReset { L"СБРОС" };
    juce::Rectangle<int> aiArea;
    void paintAiCheck (juce::Graphics&);
};

// global band-filter character (shared by Motion + Shaper)
class FilterControls : public juce::Component, private juce::Timer
{
public:
    explicit FilterControls (ClarityAudioProcessor&);
    void resized() override;
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override;
    ClarityAudioProcessor& proc;
    juce::ComboBox mode, slope;
    juce::Slider mixHz; juce::Label modeL, slopeL, mixL;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAtt, slopeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> mixAtt;
};

// 4-band motion view (each band switchable)
class MotionPanel : public juce::Component, private juce::Timer
{
public:
    explicit MotionPanel (ClarityAudioProcessor&);
    void visibilityChanged() override { if (isVisible()) startTimerHz (20); else stopTimer(); }
    void setSectionEnabled (bool motionOn);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshStates();
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    struct K { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    void setupK (K&, const juce::String& id, const juce::String& name, bool rotary);

    ClarityAudioProcessor& proc;
    std::array<std::array<K, 4>, 4> band;          // motion, spread, lean, level
    std::array<juce::TextButton, 4> bandOn;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 4> bandOnAtt;
    std::array<K, 3> xover;
    K rate;
    FilterControls filter;
    bool sectionOn = true;
    std::array<int, 4> lastOn { -1, -1, -1, -1 };
    std::array<juce::Rectangle<int>, 4> colArea, meterArea;
    std::array<std::array<float, 2>, 4> shownDrift {};
};

// tri-band shaper / clipper view
class ShaperPanel : public juce::Component, private juce::Timer
{
public:
    explicit ShaperPanel (ClarityAudioProcessor&);
    void visibilityChanged() override { if (isVisible()) startTimerHz (15); else stopTimer(); }
    void setSectionEnabled (bool on);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshStates();
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    struct K { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    void setupK (K&, const juce::String& id, const juce::String& name, bool rotary);
    void setupBox (juce::ComboBox&, const juce::String& id, std::unique_ptr<CA>&);

    ClarityAudioProcessor& proc;
    struct Band
    {
        juce::TextButton on { L"ВКЛ" };
        std::array<juce::TextButton, 3> harm { juce::TextButton { L"НЕЧЁТ" }, juce::TextButton { L"ЧЁТ" }, juce::TextButton { L"ОБА" } };
        std::unique_ptr<BA> onAtt;
        juce::ComboBox curve; std::unique_ptr<CA> curveAtt;
        K drive, ceil, mix, h2, h3, out, asymAmt;
        juce::Rectangle<int> area, curveArea;
    };
    std::array<Band, 3> bands;
    std::array<K, 2> xover;
    FilterControls filter;
    juce::TextButton clipOn { L"КЛИППЕР" }, suggestBtn { L"ЗАДАТЬ" };
    std::unique_ptr<BA> clipOnAtt;
    juce::ComboBox clipMode; std::unique_ptr<CA> clipModeAtt;
    K clipCeil, clipLook;
    juce::Label suggestL;
    juce::Rectangle<int> clipArea;
    bool sectionOn = true;
    std::array<int, 8> last {};
};

// DE-CLICK section of the right panel (AI syllable snaps; 1.5.2: moved from under the CLEAN graph). 1.5: the transient shaper moved into the MATRIX (per band).
class TransientPanel : public juce::Component, private juce::Timer
{
public:
    explicit TransientPanel (ClarityAudioProcessor&);
    void visibilityChanged() override { if (isVisible()) startTimerHz (10); else stopTimer(); }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    struct K { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    void setupK (K&, const char* id, const juce::String& name, const juce::String& tip);
    ClarityAudioProcessor& proc;
    juce::TextButton dcOn { L"ВКЛ" };
    std::unique_ptr<BA> dcOnAtt;
    K dcAmount, dcSens;
    juce::Rectangle<int> dcArea;
    int shownClicks = -1, lastOn = -1;
};

// 1.5: MATRIX view of the SHAPER hub - one column per band (after Panomatrix):
// STEREO (mid/side) + HITS/TAILS (transient/sustain) weighting of the band delta, DYNAMICS (mmCompressor core, down/up/dual),
// HARMONICS odd/even/both + SATURATION drive, band OUTPUT.
class MatrixPanel : public juce::Component, private juce::Timer
{
public:
    explicit MatrixPanel (ClarityAudioProcessor&);
    void visibilityChanged() override { if (isVisible()) startTimerHz (20); else stopTimer(); }
    void setSectionEnabled (bool on) { if (on != sectionOn) { sectionOn = on; last.fill (-1); refreshStates(); } }
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void refreshStates();
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    struct K { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    void setupK (K&, const juce::String& id, const juce::String& name, int style, const juce::String& tip);
    void setChoice (const juce::String& id, int index);

    ClarityAudioProcessor& proc;
    struct Col
    {
        K ms, ts, trAtk, trSus, ratio, upRatio, floor, thr, att, rel, drive, out;
        juce::TextButton dynOn { "" }, satOn { "" }, dir { L"ВНИЗ" }, autoAtt { L"АВТО" }, autoRel { L"АВТО" };
        std::unique_ptr<BA> dynOnAtt, satOnAtt, autoAttAtt, autoRelAtt;
        juce::ComboBox model; std::unique_ptr<CA> modelAtt;
        juce::ComboBox curve; std::unique_ptr<CA> curveAtt;   // 1.5.5: saturation curve = per-band clipper (Soft / Hard Clip ...)
        std::array<juce::TextButton, 3> harm { juce::TextButton { L"НЕЧЁТ" }, juce::TextButton { L"ЧЁТ" }, juce::TextButton { L"ОБА" } };
        juce::Rectangle<int> area, secMatrix, secTrans, secDyn, secSat, secOut, meter, harmArea;   // 1.5.5: secTrans = own TRANSIENT SHAPER box
        float shownDyn = 0.0f;
    };
    std::array<Col, 3> cols;
    bool sectionOn = true;
    std::array<int, 20> last {};
};

// 1.5: SHAPER hub - sub-tabs MATRIX / SAT (processing order is unchanged)
class ShaperHub : public juce::Component
{
public:
    explicit ShaperHub (ClarityAudioProcessor&);
    void setSectionEnabled (bool on) { sat.setSectionEnabled (on); matrix.setSectionEnabled (on); }
    void paint (juce::Graphics&) override;
    void resized() override;
    void showSub (int s);

private:
    MatrixPanel matrix;
    ShaperPanel sat;
    juce::TextButton subMatrix { L"МАТРИЦА" }, subSat { L"НАСЫЩЕНИЕ / КЛИППИНГ" };
};

class ClarityMainView : public juce::Component, private juce::Timer
{
public:
    static constexpr int baseW = 1060, baseH = 740;
    explicit ClarityMainView (ClarityAudioProcessor&);
    ~ClarityMainView() override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    struct Knob
    {
        juce::Slider slider; juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    };
    struct Bar
    {
        juce::Slider slider; juce::Label label;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
    };
    void setupKnob (Knob&, const char* id, const juce::String& name);
    void setupBar (Bar&, const char* id, const juce::String& name);
    void refreshPresetLabel();

    ClarityAudioProcessor& proc;
    ClarityLookAndFeel lnf;
    juce::TooltipWindow tooltips { this, 600 };
    ReductionGraph graph;
    MotionPanel motionPanel;
    ShaperHub shaperHub;
    TransientPanel declick;   // right panel, between ADVANCED and VOLUME (always visible)
    AnalyzerView analyzer;
    MeterStrip meters;
    juce::TextButton tabClean { L"ОЧИСТКА" }, tabMotion { L"ДВИЖЕНИЕ" }, tabShaper { L"ШЕЙПЕР" }, tabAnalyzer { L"АНАЛИЗАТОР" };
    void showTab (int t);
    juce::ComboBox resBox, osLiveBox, osRenderBox;
    juce::Label resL, osLiveL, osRenderL;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> resAtt, osLiveAtt, osRenderAtt;

    juce::TextButton prevBtn { "<" }, nextBtn { ">" }, saveBtn { L"СОХР." };
    void showPresetMenu();
    void askSavePreset();
    juce::String shownPresetName;
    juce::TextButton presetBtn;
    juce::TextButton bypassBtn { L"Обход" }, deltaBtn { L"Разница" }, liveBtn { L"ЭФИР" }, matchBtn { L"СРАВНЯТЬ" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAtt, deltaAtt, liveAtt, matchAtt;
    juce::String abText;                       // 1.0.2: "A/B +1.8 dB" in the MONITOR header while matching is active
    juce::Rectangle<int> abTextArea;
    juce::TextButton cleanTgl { L"ОЧИСТКА" }, enhanceTgl { L"СИНТЕЗ" }, motionTgl { L"ДВИЖЕНИЕ" }, satTgl { L"ШЕЙПЕР" };
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>, 4> blockAtt;
    void updateSectionStates();
    std::array<int, 5> lastStates { -1, -1, -1, -1, -1 };   // clean, resynth, motion, shaper, live

    Knob strength, detail, attack, release, bright;
    Knob eSub, eSubFreq, eLow, eMid, eHigh, eAir, eAirBand, eAirBandHz;
    Bar harmonic, percussive, knee, transient, resDepth, resSel, resThr, range, mix, masking, holeFill, output, input;   // holeFill: 1.0.3
    juce::TextButton linkBtn { L"СВЯЗЬ" }, autoGainBtn { L"АВТОУРОВЕНЬ" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> linkAtt, autoGainAtt;
    // volume link: moving one volume moves the other inversely (GUI gang, like hardware)
    float lastIn = 0.0f, lastOut = 0.0f; bool ganging = false;
    void gang (bool fromInput);
    int shownPreset = -1;
    juce::Rectangle<int> enhanceArea;
    std::array<juce::Rectangle<int>, 3> eCards;   // 1.5.2: RESYNTHESIS cards LOW | MID/HIGH | AIR
    int shownAirIdx = -1, shownSubNote = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ClarityMainView)
};

// Host-facing editor: freely resizable (fixed aspect), scales the whole UI as one unit.
class ClarityEditor : public juce::AudioProcessorEditor
{
public:
    explicit ClarityEditor (ClarityAudioProcessor&);
    void resized() override;
    void paint (juce::Graphics& g) override { g.fillAll (ClarityColours::bg); }

private:
    ClarityAudioProcessor& proc;
    ClarityMainView view;
    bool ready = false;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ClarityEditor)
};
