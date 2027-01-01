// EasyAudio 1.0.4 by lichess12345, GNU AGPL-3.0.
// Modified for Clearwave on 2027-01-01. Russian UI, tooltips and layout.
#include "PluginProcessor.h"
#include "PluginEditor.h"

using APVTS = juce::AudioProcessorValueTreeState;

static constexpr std::array<float, 4> defaultNodeHz  { 100.0f, 400.0f, 3000.0f, 9000.0f };
static constexpr std::array<float, 4> defaultNodeAmt { -0.8f, -0.3f, 0.2f, 0.5f };

// JUCE sliders send the complete displayed string back on text entry. Keep
// formatting separate from parameter IDs, automation and stored numeric values.
static float readRussianValue (juce::String text, bool percent)
{
    text = text.trim().replaceCharacter (',', '.').replaceCharacter (0x2212, '-')
                      .replaceCharacter (0xa0, ' ').removeCharacters (" ");
    if (text.startsWith ("1:")) text = text.substring (2);
    const bool khz = text.endsWith (juce::String (L"кГц")) || text.endsWith (juce::String (L"кгц"))
                  || text.endsWith (juce::String (L"КГц")) || text.endsWithIgnoreCase ("khz");
    const bool left = text.startsWith (juce::String (L"Л")) || text.startsWith (juce::String (L"л"));
    const bool right = text.startsWith (juce::String (L"П")) || text.startsWith (juce::String (L"п"));
    const bool negativeFocus = text.contains (juce::String (L"Края")) || text.contains (juce::String (L"Хвост"));
    if (text.startsWith (juce::String (L"Только"))) return negativeFocus ? -1.0f : 1.0f;
    const auto number = text.retainCharacters ("0123456789.+-");
    float value = number.getFloatValue();
    if (khz) return value * 1000.0f;
    if (left || right || percent || text.endsWithChar ('%')) value /= 100.0f;
    return left || negativeFocus ? -std::abs (value) : value;
}

APVTS::ParameterLayout ClarityAudioProcessor::createLayout()
{
    using namespace juce;
    std::vector<std::unique_ptr<RangedAudioParameter>> p;
    auto pct = [] (float v, int) { return String (juce::roundToInt (v * 100.0f)) + L" %"; };
    auto ms  = [] (float v, int) { return String (juce::roundToInt (v)) + L" мс"; };
    auto db  = [] (float v, int) { return String (v, 1) + L" дБ"; };
    auto two = [] (float v, int) { return String (v, 2); };
    auto hz  = [] (float v, int) { return v >= 1000.0f ? String (v / 1000.0f, 2) + L" кГц" : String (juce::roundToInt (v)) + L" Гц"; };

    auto add = [&] (const String& id, const String& name, NormalisableRange<float> r, float def,
                    std::function<String (float, int)> fmt, const String& label = {})
    {
        const bool percent = fmt (def, 0).endsWithChar ('%');
        auto display = [fmt] (float value, int maxLength)
        {
            const auto result = fmt (value, maxLength);
            return result.endsWithChar ('.') ? result : result.replaceCharacter ('.', ',');
        };
        auto parse = [percent] (const String& value) { return readRussianValue (value, percent); };
        p.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def,
                     AudioParameterFloatAttributes().withStringFromValueFunction (display)
                                                    .withValueFromStringFunction (parse).withLabel (label)));
    };

    add (ParamID::strength,   "Strength",   { 0.0f, 2.0f, 0.01f }, 1.0f, pct);
    add (ParamID::detail,     "Detail",     { 0.0f, 1.0f, 0.01f }, 0.3f, pct);
    add (ParamID::attack,     "Attack",     { 1.0f, 100.0f, 0.1f, 0.5f }, 5.0f, ms);
    add (ParamID::release,    "Release",    { 10.0f, 500.0f, 1.0f, 0.5f }, 150.0f, ms);
    add (ParamID::bright,     "Bright",     { -6.0f, 6.0f, 0.1f }, 0.0f, db);
    add (ParamID::harmonic,   "Harmonic",   { 1.0f, 5.0f, 0.01f }, 2.0f, two);
    add (ParamID::percussive, "Percussive", { 1.0f, 5.0f, 0.01f }, 2.0f, two);
    add (ParamID::knee,       "Knee",       { 0.0f, 12.0f, 0.1f }, 3.0f, db);
    add (ParamID::transient,  "Transient",  { 0.0f, 1.0f, 0.01f }, 0.5f, two);
    add (ParamID::resDepth,   "Res Depth",  { 0.0f, 1.0f, 0.01f }, 0.5f, two);
    add (ParamID::resSel,     "Selectivity",{ 0.0f, 1.0f, 0.01f }, 0.5f, two);
    add (ParamID::resThr,     "Res Threshold", { 0.0f, 12.0f, 0.1f }, 3.0f, db);
    add (ParamID::range,      "Range",      { 3.0f, 24.0f, 0.1f }, 12.0f, db);
    add (ParamID::mix,        "Mix",        { 0.0f, 1.0f, 0.01f }, 1.0f, pct);
    add (ParamID::output,     "Output",     { -24.0f, 24.0f, 0.1f }, 0.0f, db);
    add (ParamID::input,      "Input",      { -24.0f, 24.0f, 0.1f }, 0.0f, db);
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::ioLink, 1 }, "Volume Link", true));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::autoGain, 1 }, "Auto Gain (Out = In)", true));

    // Enhance
    add (ParamID::sub,      "Sub",        { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    // sub upper limit as a musical note (E1 .. C3), so it can follow the key of the song
    {
        StringArray notes;
        static const char* nn[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        for (int m = 28; m <= 48; ++m)   // MIDI 28 = E1 .. 48 = C3
            notes.add (String (nn[m % 12]) + String (m / 12 - 1) + "  " + String (440.0 * std::pow (2.0, (m - 69) / 12.0), 1).replaceCharacter ('.', ',') + L" Гц");
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::subNote, 1 }, "Sub Note", notes, 12));   // E2 82.4 Hz
    }
    add (ParamID::lowHarm,  "Low Harmonics",  { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    add (ParamID::midHarm,  "Mid Harmonics",  { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    add (ParamID::highHarm, "High Harmonics", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    add (ParamID::air,      "Air",        { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    add (ParamID::airBand,  "Air Band",   { 0.0f, 15.0f, 0.1f }, 0.0f, db);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::airBandHz, 1 }, "Air Band Freq",
                 StringArray { juce::String (L"2,5 кГц"), L"5 кГц", L"10 кГц", L"15 кГц", L"20 кГц", L"40 кГц" }, 2));   // 10 kHz: clearly audible
    // stereo (analyzer tab): bass mono below / width above
    add (ParamID::monoAmt, "Mono Below", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    add (ParamID::monoHz,  "Mono Freq",  { 20.0f, 300.0f, 1.0f, 0.5f }, 120.0f, hz);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::monoSlope, 1 }, "Mono Slope",
                 StringArray { juce::String (L"12 дБ/окт."), L"24 дБ/окт.", L"48 дБ/окт." }, 1));
    add (ParamID::width,   "Width", { 0.0f, 4.0f, 0.01f, 0.5f }, 1.0f, pct);
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::monoAll, 1 }, "Mono", false));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::audition, 1 }, "Bass Audition", false));
    add (ParamID::balance, "Balance", { -1.0f, 1.0f, 0.01f }, 0.0f,
         [] (float v, int) { return std::abs (v) < 0.005f ? String (L"Ц") : (v < 0 ? L"Л " : L"П ") + String (juce::roundToInt (std::abs (v) * 100)); });
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::stereoOn, 1 }, "Stereo / MS-EQ On", true));
    add (ParamID::midVol,  "Mid Volume",  { -24.0f, 12.0f, 0.1f }, 0.0f, db);
    add (ParamID::sideVol, "Side Volume", { -24.0f, 12.0f, 0.1f }, 0.0f, db);
    for (int c = 0; c < 2; ++c)
    {
        const String cn = c == 0 ? "Mid EQ " : "Side EQ ";
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::eq (c, "HpOn"), 1 },   cn + "High Pass On", false));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::eq (c, "BellOn"), 1 }, cn + "Bell On", false));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::eq (c, "LpOn"), 1 },   cn + "Low Pass On", false));
        add (ParamID::eq (c, "LowCut"),   cn + "High Pass", { 20.0f, 1000.0f, 1.0f, 0.3f }, 80.0f, hz);
        add (ParamID::eq (c, "BellFreq"), cn + "Bell Freq", { 30.0f, 18000.0f, 1.0f, 0.3f }, 1000.0f, hz);
        add (ParamID::eq (c, "BellGain"), cn + "Bell Gain", { -18.0f, 18.0f, 0.1f }, 0.0f, db);
        add (ParamID::eq (c, "BellQ"),    cn + "Bell Q",    { 0.2f, 6.0f, 0.01f, 0.5f }, 0.7f, two);
        add (ParamID::eq (c, "HighCut"),  cn + "Low Pass",  { 1000.0f, 22000.0f, 1.0f, 0.4f }, 12000.0f, hz);
    }

    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::resolution, 1 }, "Resolution",
                 StringArray { juce::String (L"Обычное"), L"Двойное" }, 0));

    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::osLive, 1 }, "Oversampling Live",
                 StringArray { juce::String (L"Выкл."), L"Среднее", L"Высокое" }, 1));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::osRender, 1 }, "Oversampling Render",
                 StringArray { juce::String (L"Выкл."), L"Среднее", L"Высокое" }, 2));

    // global band-filter character (Motion + Shaper)
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::xMode, 1 }, "Band Filter",
                 StringArray { juce::String (L"Мин. фаза"), L"Аналоговый", L"Смешанный", L"Лин. фаза", L"Без звона НЧ" }, 2));   // 1.0.1: Low Pre-Ring appended (old indices unchanged)
    add (ParamID::xMixHz, "Mixed Split", { 60.0f, 400.0f, 1.0f, 0.5f }, 250.0f, hz);   // 1.0.0: 140 -> 250 Hz so the default 150 Hz crossover is min phase
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::xSlope, 1 }, "Linear Slope",
                 StringArray { juce::String (L"12 дБ/окт."), L"24 дБ/окт.", L"48 дБ/окт." }, 1));
    add (ParamID::motionRate, "Motion Rate", { 0.05f, 3.0f, 0.01f, 0.5f }, 0.4f,
         [] (float v, int) { return String (v, 2) + L" Гц"; });
    const float xdef[3] = { 150.0f, 1200.0f, 6000.0f };
    for (int i = 0; i < 3; ++i)
        add (ParamID::xover (i), "Crossover " + String (i + 1), { 40.0f, 16000.0f, 1.0f, 0.3f }, xdef[i], hz);
    const char* bandName[4] = { "Low", "Low-Mid", "High-Mid", "High" };
    for (int b = 0; b < 4; ++b)
    {
        const String bn = bandName[b];
        add (ParamID::bMotion (b), bn + " Motion", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
        add (ParamID::bSpread (b), bn + " Spread", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
        add (ParamID::bLean (b),   bn + " Lean",   { -1.0f, 1.0f, 0.01f }, 0.0f,
             [] (float v, int) { return std::abs (v) < 0.005f ? String (L"Ц") : (v < 0 ? L"Л " : L"П ") + String (juce::roundToInt (std::abs (v) * 100)); });
        add (ParamID::bLevel (b),  bn + " Level",  { -12.0f, 12.0f, 0.1f }, 0.0f, db);
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::bOn (b), 1 }, bn + " Motion On", true));
    }

    // Shaper: 3 bands
    add (ParamID::shX (0), "Shaper Crossover 1", { 40.0f, 16000.0f, 1.0f, 0.3f }, 150.0f, hz);
    add (ParamID::shX (1), "Shaper Crossover 2", { 40.0f, 16000.0f, 1.0f, 0.3f }, 2500.0f, hz);
    const char* sName[3] = { "Shaper Low", "Shaper Mid", "Shaper High" };
    for (int b = 0; b < 3; ++b)
    {
        const String bn = sName[b];
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::sp (b, "On"), 1 }, bn + " On", false));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::sp (b, "Curve"), 1 }, bn + " Curve",
                     StringArray { juce::String (L"Линейная"), L"Мягкий", L"Жёсткий", L"Гип. танг.", L"Синус", L"Треуг." }, 1));
        add (ParamID::sp (b, "Drive"), bn + " Drive", { 0.0f, 24.0f, 0.1f }, 0.0f, db);
        add (ParamID::sp (b, "Ceil"),  bn + " Ceiling", { -24.0f, 0.0f, 0.1f }, 0.0f, db);
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::sp (b, "Asym"), 1 }, bn + " Asymmetric (legacy)", false));
        add (ParamID::sp (b, "AsymAmt"), bn + " Asym Amount", { 0.0f, 1.0f, 0.01f }, 0.3f, pct);
        add (ParamID::sp (b, "H2"),  bn + " 2nd Harmonic", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
        add (ParamID::sp (b, "H3"),  bn + " 3rd Harmonic", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
        add (ParamID::sp (b, "Mix"), bn + " Mix", { 0.0f, 1.0f, 0.01f }, 1.0f, pct);
        add (ParamID::sp (b, "Out"), bn + " Output", { -12.0f, 12.0f, 0.1f }, 0.0f, db);
    }
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::clipOn, 1 }, "Clipper On", false));
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::clipMode, 1 }, "Clipper Mode", StringArray { juce::String (L"Мягкий"), L"Жёсткий" }, 0));
    add (ParamID::clipCeil, "Clipper Ceiling", { -12.0f, 0.0f, 0.1f }, -0.3f, db);
    add (ParamID::clipLook, "Clipper Lookahead", { 0.0f, 5.0f, 0.05f }, 0.0f,
         [] (float v, int) { return v < 0.025f ? String (L"Выкл.") : String (v, 2) + L" мс"; });

    for (int i = 0; i < 4; ++i)
    {
        add (ParamID::nodeFreq (i), "Node " + String (i + 1) + " Freq", { 20.0f, 20000.0f, 1.0f, 0.25f }, defaultNodeHz[(size_t) i], hz);
        add (ParamID::nodeAmt (i),  "Node " + String (i + 1) + " Amount", { -1.0f, 1.0f, 0.01f }, defaultNodeAmt[(size_t) i], pct);
    }

    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::delta, 1 }, "Delta", false));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::bypass, 1 }, "Bypass", false));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::cleanOn, 1 },   "Clean On", true));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::enhanceOn, 1 }, "Resynthesis On", true));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::motionOn, 1 },  "Motion On", true));
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::satOn, 1 },     "Shaper On", true));
    // appended (1.2.0): default 0 keeps every existing project and preset bit-identical
    add (ParamID::masking, "Masking", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    // appended (1.3.0)
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::liveMode, 1 }, "Live (Low Latency)", false));
    // appended (1.4.0): TRANSIENT tab, off by default
    auto signedPct = [] (float v, int) { return (v > 0.004f ? "+" : "") + String (juce::roundToInt (v * 100.0f)) + L" %"; };
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::declickOn, 1 }, "De-Click On", false));
    add (ParamID::declickAmt,  "De-Click Amount",      { 0.0f, 1.0f, 0.01f }, 0.7f, pct);
    add (ParamID::declickSens, "De-Click Sensitivity", { 0.0f, 1.0f, 0.01f }, 0.5f, pct);
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::tsOn, 1 }, "Transient Shaper On (legacy)", false));
    add (ParamID::tsAttack,  "Transient Attack (legacy)",  { -1.0f, 1.0f, 0.01f }, 0.0f, signedPct);
    add (ParamID::tsSustain, "Transient Sustain (legacy)", { -1.0f, 1.0f, 0.01f }, 0.0f, signedPct);
    // appended (1.5): SHAPER hub / MATRIX view, per band. Defaults are neutral (= 1.4 sound).
    for (int b = 0; b < 3; ++b)
    {
        const String bn = sName[b];
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::sp (b, "DynOn"), 1 }, bn + " Dynamics On", false));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::sp (b, "DynDir"), 1 }, bn + " Dynamics Direction",
                     StringArray { juce::String (L"Вниз"), L"Вверх", L"Оба" }, 0));
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::sp (b, "DynModel"), 1 }, bn + " Dynamics Model",
                     StringArray { juce::String (L"Цифра"), "VCA", "FET", L"Оптика", L"Лампа", L"ШИМ" }, 0));
        add (ParamID::sp (b, "DynThr"),   bn + " Threshold", { -60.0f, 0.0f, 0.1f }, -18.0f, db);
        add (ParamID::sp (b, "DynRatio"), bn + " Ratio", { 1.0f, 20.0f, 0.01f, 0.4f }, 2.0f,
             [] (float v, int) { return "1:" + String (v, v < 10.0f ? 1 : 0); });
        add (ParamID::sp (b, "DynAtt"),   bn + " Attack", { 0.1f, 100.0f, 0.01f, 0.35f }, 10.0f, [] (float v, int) { return String (v, v < 10.0f ? 1 : 0) + L" мс"; });
        add (ParamID::sp (b, "DynRel"),   bn + " Release", { 5.0f, 1000.0f, 0.1f, 0.35f }, 120.0f, ms);
        p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::sp (b, "Harm"), 1 }, bn + " Harmonics",
                     StringArray { juce::String (L"Нечётные"), L"Чётные", L"Оба" }, 0));
        add (ParamID::sp (b, "TrAtk"), bn + " Punch",  { -1.0f, 1.0f, 0.01f }, 0.0f, signedPct);
        add (ParamID::sp (b, "TrSus"), bn + " Tail", { -1.0f, 1.0f, 0.01f }, 0.0f, signedPct);
        // 1.5.5: plain-language value texts (was "L/R", "100 % M", "Full", "40 % T")
        auto focusText = [] (const wchar_t* both, const wchar_t* pos, const wchar_t* neg)
        {
            return [=] (float v, int) -> String
            {
                const int i = juce::roundToInt (std::abs (v) * 100.0f);
                if (i == 0)   return both;
                if (i == 100) return String (L"Только ") + (v > 0 ? pos : neg);
                return String (v > 0 ? pos : neg) + " " + String (i) + L" %";
            };
        };
        add (ParamID::sp (b, "MS"), bn + " Stereo Focus", { -1.0f, 1.0f, 0.01f }, 0.0f, focusText (L"Центр и края", L"Центр", L"Края"));
        add (ParamID::sp (b, "TS"), bn + " Hits/Tails Focus", { -1.0f, 1.0f, 0.01f }, 0.0f, focusText (L"Удар и хвост", L"Удар", L"Хвост"));
    }
    // appended (1.5.1): auto attack / auto release of the band dynamics
    for (int b = 0; b < 3; ++b)
    {
        const String bn = sName[b];
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::sp (b, "DynAutoAtt"), 1 }, bn + " Auto Attack", false));
        p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::sp (b, "DynAutoRel"), 1 }, bn + " Auto Release", false));
        add (ParamID::sp (b, "DynUpRatio"), bn + " Upward Ratio (Dual)", { 1.0f, 20.0f, 0.01f, 0.4f }, 2.0f,
             [] (float v, int) { return "1:" + String (v, v < 10.0f ? 1 : 0); });
    }
    // appended (1.5.2): upward floor - below it the upward lift fades out (no noise / silence pumped up)
    for (int b = 0; b < 3; ++b)
        add (ParamID::sp (b, "DynFloor"), String (sName[b]) + " Upward Floor", { -90.0f, -20.0f, 0.1f }, -60.0f,
             [] (float v, int) { return String (v, 0) + L" дБ"; });
    // appended (EasyAudio 1.0.2): level-matched A/B. Off by default: bypass stays bit-exact.
    p.push_back (std::make_unique<AudioParameterBool> (ParameterID { ParamID::abMatch, 1 }, "A/B Match", false));
    // appended (EasyAudio 1.0.3): CLEAN hole fill, default 0 keeps every existing project and preset bit-identical
    add (ParamID::holeFill, "Hole Fill", { 0.0f, 1.0f, 0.01f }, 0.0f, pct);
    // appended (EasyAudio 1.0.4): LIVE has its own bass-mono filter: its minimum-phase side filter turns the phase of panned sources, a lower
    // corner and a gentler slope keep that small (the linear-phase normal mode has no such limit)
    add (ParamID::monoHzLive, "Mono Freq (LIVE)", { 20.0f, 300.0f, 1.0f, 0.5f }, 60.0f, hz);
    p.push_back (std::make_unique<AudioParameterChoice> (ParameterID { ParamID::monoSlopeLive, 1 }, "Mono Slope (LIVE)",
                 StringArray { juce::String (L"12 дБ/окт."), L"24 дБ/окт.", L"48 дБ/окт." }, 0));
    return { p.begin(), p.end() };
}

ClarityAudioProcessor::ClarityAudioProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "STATE", createLayout())
{
}

bool ClarityAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == out;
}

void ClarityAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    preparedChannels = std::max (1, getTotalNumOutputChannels());
    const int nch = preparedChannels;
    const bool live = apvts.getRawParameterValue (ParamID::liveMode)->load() > 0.5f;
    livePrepared.store (live);

    // LIVE: one short STFT (512 @ 48k), no Multi split. Standard: 2048 + Multi (4096 / 1024).
    engine.prepare (sampleRate, samplesPerBlock, nch, live ? -2 : 0);
    engineLow.prepare (sampleRate, samplesPerBlock, nch, +1);
    engineHigh.prepare (sampleRate, samplesPerBlock, nch, -1);

    // fixed 2 kHz split for Multi resolution: linear phase, 12 dB/oct shape, short (~5 ms) -> minimal pre-ringing
    split2k.prepare (sampleRate, nch, 1, sampleRate > 100000.0 ? 1024 : (sampleRate > 50000.0 ? 512 : 256), 64);
    clarity::BandSplitter::Config c2; c2.mode = clarity::XoverMode::Linear; c2.slope = 2; c2.hz[0] = 2000.0f;
    split2k.setConfig (c2);
    const int lat = live ? engine.getLatencySamples() : engineLow.getLatencySamples() + split2k.getLatency();
    padStd.prepare (nch, lat - engine.getLatencySamples());
    padHigh.prepare (nch, engineLow.getLatencySamples() - engineHigh.getLatencySamples());
    dryDelay.prepare (nch, lat);

    lowBuf.setSize (nch, samplesPerBlock); highBuf.setSize (nch, samplesPerBlock); dryBuf.setSize (nch, samplesPerBlock);

    chain.prepare (sampleRate, samplesPerBlock, nch, live);
    // long FIR for bass mono + M/S EQ (fine resolution down to ~40 Hz); LIVE: minimum phase, short partitions
    stereo.prepare (sampleRate, samplesPerBlock, 2 * clarity::CharacterChain::firLengthFor (sampleRate), live ? 64 : clarity::CharacterChain::firPartition, live);
    const int stereoLat = stereo.getLatency();
    cleanWasOn = false;   // engines start empty: warm up with dry, then fade in
    transStage.prepare (sampleRate, nch);
    const int transLat = transStage.getLatencySamples();
    inLoud.prepare (sampleRate, nch); outLoud.prepare (sampleRate, nch);
    abDryLoud.prepare (sampleRate, nch, true); abWetLoud.prepare (sampleRate, nch, true);
    abWetRun = 0;   // abOffset / abGain are kept (LIVE re-prepare): the offset is still valid
    tpGuard.prepare (sampleRate, nch);   // 1.5.9: constant latency (~1.2 ms) even while OUT CLIP is off
    const int guardLat = tpGuard.getLatencySamples();
    dryTotal.prepare (nch, lat + transLat + chain.getLatencySamples() + stereoLat);   // bypass then runs through tpGuard (pure delay)
    dryTotalBuf.setSize (nch, samplesPerBlock);
    capture.sampleRate = sampleRate;
    agRef = agOut = 0.0; agGain = 1.0f; agCount = 0; dcX = {}; dcY = {};
    setLatencySamples (lat + transLat + chain.getLatencySamples() + stereoLat + guardLat);
}

clarity::EngineParams ClarityAudioProcessor::currentParams() const
{
    auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    auto vs = [this] (const juce::String& id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::EngineParams p;
    p.strength = v (ParamID::strength);
    p.detail = v (ParamID::detail);
    p.attackMs = v (ParamID::attack);
    p.releaseMs = v (ParamID::release);
    p.brightDb = v (ParamID::bright);
    p.harmonicMargin = v (ParamID::harmonic);
    p.percussiveMargin = v (ParamID::percussive);
    p.kneeDb = v (ParamID::knee);
    p.transient = v (ParamID::transient);
    p.resDepth = v (ParamID::resDepth);
    p.resSelectivity = v (ParamID::resSel);
    p.resThresholdDb = v (ParamID::resThr);
    p.rangeDb = v (ParamID::range);
    p.masking = v (ParamID::masking);
    p.holeFill = v (ParamID::holeFill);
    p.mix = v (ParamID::mix);
    p.outputDb = v (ParamID::output);
    p.delta = v (ParamID::delta) > 0.5f;
    p.bypass = v (ParamID::bypass) > 0.5f;
    for (int i = 0; i < 4; ++i)
    {
        p.nodeHz[(size_t) i]  = vs (ParamID::nodeFreq (i));
        p.nodeAmt[(size_t) i] = vs (ParamID::nodeAmt (i));
    }
    return p;
}

clarity::EnhanceParams ClarityAudioProcessor::currentEnhance() const
{
    auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::EnhanceParams e;
    e.sub = v (ParamID::sub);
    e.subFreq = (float) (440.0 * std::pow (2.0, (28 + (int) v (ParamID::subNote) - 69) / 12.0));
    e.lowHarm = v (ParamID::lowHarm); e.midHarm = v (ParamID::midHarm); e.highHarm = v (ParamID::highHarm);
    e.air = v (ParamID::air);
    // regeneration starts where the air band sits (kept inside the range where it makes sense)
    static constexpr float airHzTab[6] = { 2500.0f, 5000.0f, 10000.0f, 15000.0f, 20000.0f, 40000.0f };
    e.airFreq = juce::jlimit (6000.0f, 16000.0f, airHzTab[juce::jlimit (0, 5, (int) v (ParamID::airBandHz))]);
    return e;
}

static clarity::FilterCfg filterCfg (const juce::AudioProcessorValueTreeState& apvts)
{
    clarity::FilterCfg f;
    f.mode = (clarity::XoverMode) juce::jlimit (0, 4, (int) apvts.getRawParameterValue (ParamID::xMode)->load());
    f.mixHz = apvts.getRawParameterValue (ParamID::xMixHz)->load();
    const int sl = (int) apvts.getRawParameterValue (ParamID::xSlope)->load();
    f.slope = sl == 0 ? 2 : (sl == 1 ? 4 : 8);
    return f;
}

clarity::MotionParams ClarityAudioProcessor::currentMotion() const
{
    auto v = [this] (const juce::String& id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::MotionParams m;
    for (int b = 0; b < 4; ++b)
    {
        auto& bm = m.band[(size_t) b];
        bm.on = v (ParamID::bOn (b)) > 0.5f;
        bm.motion = v (ParamID::bMotion (b)); bm.spread = v (ParamID::bSpread (b)); bm.lean = v (ParamID::bLean (b));
        bm.levelDb = v (ParamID::bLevel (b));
    }
    for (int i = 0; i < 3; ++i) m.xoverHz[(size_t) i] = v (ParamID::xover (i));
    m.rateHz = v (ParamID::motionRate);
    m.filter = filterCfg (apvts);
    m.enabled = v (ParamID::motionOn) > 0.5f;
    return m;
}

clarity::ShaperParams ClarityAudioProcessor::currentShaper() const
{
    auto v = [this] (const juce::String& id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::ShaperParams s;
    for (int b = 0; b < 3; ++b)
    {
        auto& sb = s.band[(size_t) b];
        sb.on = v (ParamID::sp (b, "On")) > 0.5f;
        sb.curve = (clarity::Curve) juce::jlimit (0, 5, (int) v (ParamID::sp (b, "Curve")));
        sb.driveDb = v (ParamID::sp (b, "Drive")); sb.ceilDb = v (ParamID::sp (b, "Ceil"));
        sb.asymAmt = v (ParamID::sp (b, "AsymAmt"));   // 'asym' follows the harmonics choice (below)
        sb.h2 = v (ParamID::sp (b, "H2")); sb.h3 = v (ParamID::sp (b, "H3"));
        sb.mix = v (ParamID::sp (b, "Mix")); sb.outDb = v (ParamID::sp (b, "Out"));
        sb.dynOn = v (ParamID::sp (b, "DynOn")) > 0.5f;
        sb.dynDir = juce::roundToInt (v (ParamID::sp (b, "DynDir")));
        sb.dynModel = juce::roundToInt (v (ParamID::sp (b, "DynModel")));
        sb.dynThrDb = v (ParamID::sp (b, "DynThr")); sb.dynRatio = v (ParamID::sp (b, "DynRatio"));
        sb.dynAttMs = v (ParamID::sp (b, "DynAtt")); sb.dynRelMs = v (ParamID::sp (b, "DynRel"));
        sb.dynAutoAtt = v (ParamID::sp (b, "DynAutoAtt")) > 0.5f; sb.dynAutoRel = v (ParamID::sp (b, "DynAutoRel")) > 0.5f;
        sb.dynUpRatio = v (ParamID::sp (b, "DynUpRatio"));
        sb.dynFloorDb = v (ParamID::sp (b, "DynFloor"));
        sb.harm = juce::roundToInt (v (ParamID::sp (b, "Harm")));
        sb.asym = sb.harm != 0;
        sb.trAttack = v (ParamID::sp (b, "TrAtk")); sb.trSustain = v (ParamID::sp (b, "TrSus"));
        sb.msBias = v (ParamID::sp (b, "MS")); sb.tsBias = v (ParamID::sp (b, "TS"));
    }
    s.xoverHz = { v (ParamID::shX (0)), v (ParamID::shX (1)) };
    s.filter = filterCfg (apvts);
    s.clipOn = v (ParamID::clipOn) > 0.5f;
    s.clipMode = (int) v (ParamID::clipMode);
    s.clipDb = v (ParamID::clipCeil);
    s.lookMs = v (ParamID::clipLook);
    s.enabled = v (ParamID::satOn) > 0.5f;
    return s;
}

void ClarityAudioProcessor::handleAsyncUpdate()
{
    const double sr = getSampleRate();
    if (sr <= 0.0) return;
    suspendProcessing (true);                      // waits for the running block, then blocks the audio callback
    prepareToPlay (sr, getBlockSize());
    suspendProcessing (false);
}

void ClarityAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    if ((apvts.getRawParameterValue (ParamID::liveMode)->load() > 0.5f) != livePrepared.load())
        triggerAsyncUpdate();                      // keeps running in the old mode until re-prepared
    const int nch = std::min (buffer.getNumChannels(), preparedChannels);
    for (int c = getTotalNumInputChannels(); c < buffer.getNumChannels(); ++c)
        buffer.clear (c, 0, buffer.getNumSamples());
    auto on = [this] (const char* id) { return apvts.getRawParameterValue (id)->load() > 0.5f; };
    const auto ep = currentParams();
    const bool cleanOn = on (ParamID::cleanOn);

    const int n = buffer.getNumSamples();
    if (n > lowBuf.getNumSamples())   // host sent a bigger block than announced
    {
        lowBuf.setSize (nch, n, false, false, true); highBuf.setSize (nch, n, false, false, true); dryBuf.setSize (nch, n, false, false, true);
        dryTotalBuf.setSize (nch, n, false, false, true);
    }
    // untouched input for the global bypass (before the input gain)
    for (int c = 0; c < nch; ++c) dryTotalBuf.copyFrom (c, 0, buffer, c, 0, n);
    dryTotal.process (dryTotalBuf.getArrayOfWritePointers(), nch, n);

    const float inDb = apvts.getRawParameterValue (ParamID::input)->load();
    if (std::abs (inDb) > 0.001f && ! ep.bypass)
        buffer.applyGain (0, n, juce::Decibels::decibelsToGain (inDb));
    capture.push (0, buffer.getReadPointer (0), nch > 1 ? buffer.getReadPointer (1) : nullptr, n);
    inMeter.measure (buffer, nch, n);
    inLoud.process (buffer.getReadPointer (0), nch > 1 ? buffer.getReadPointer (1) : nullptr, n);

    // latency-matched dry copy (exact bypass in both modes)
    for (int c = 0; c < nch; ++c) dryBuf.copyFrom (c, 0, buffer, c, 0, n);
    dryDelay.process (dryBuf.getArrayOfWritePointers(), nch, n);

    // CLEAN off: the spectral engines (FFT) are not computed at all; the latency-matched dry is used.
    // When it is switched back on the engines restart from silence and fade in once they are filled.
    if (cleanOn && ! ep.bypass)
    {
        if (! cleanWasOn) { engine.reset(); engineLow.reset(); engineHigh.reset(); cleanFade = -cleanWarmup(); }
        processClean (buffer, nch, n, ep, true);
        if (cleanFade < fadeLen)   // warm-up: dry until the engines are filled, then a short crossfade
        {
            for (int i = 0; i < n; ++i, ++cleanFade)
            {
                const float w = cleanFade <= 0 ? 0.0f : std::min (1.0f, (float) cleanFade / (float) fadeLen);
                for (int c = 0; c < nch; ++c)
                {
                    float* d = buffer.getWritePointer (c);
                    d[i] = dryBuf.getSample (c, i) + w * (d[i] - dryBuf.getSample (c, i));
                }
            }
        }
    }
    cleanWasOn = cleanOn && ! ep.bypass;

    if (ep.bypass || ! cleanOn)                   // clean off / bypass: exact delayed dry
        for (int c = 0; c < nch; ++c) buffer.copyFrom (c, 0, dryBuf, c, 0, n);
    if (ep.delta && ! cleanOn && ! ep.bypass)     // nothing is removed while CLEAN is off
        for (int c = 0; c < nch; ++c) buffer.clear (c, 0, n);

    const bool wet = ! ep.bypass && ! ep.delta;

    // TRANSIENT (1.4.0): de-click + shaper right after CLEAN; always runs its delay (constant latency)
    transStage.process (buffer.getArrayOfWritePointers(), nch, n, currentTransient(), wet);

    const auto mp = currentMotion();
    const auto sp = currentShaper();
    const bool offline = isNonRealtime();
    renderingNow.store (offline);
    // Off / Mid / HQ (1.5): the factor follows the sample rate so the internal Nyquist reaches ~48 kHz (Mid)
    // or ~96 kHz (HQ): Mid = 2x at 44.1/48k, 1x from 88.2k; HQ = 4x at 44.1/48k, 2x at 88.2/96k, 1x at 176.4/192k.
    // (1.4 states: 2x -> Mid, 4x / 8x -> HQ, the stored index is clamped)
    const int osSel = juce::roundToInt (apvts.getRawParameterValue (offline ? ParamID::osRender : ParamID::osLive)->load());
    const int lane = osSel <= 0 ? 0 : laneForTarget (osSel + 1, getSampleRate());
    // Resynthesis + Motion + Shaper (constant latency for every setting)
    chain.process (buffer, nch, lane, currentEnhance(), on (ParamID::enhanceOn), mp, sp, wet);

    if (ep.bypass)                                 // global bypass: bit-exact, latency-matched dry
        for (int c = 0; c < nch; ++c) buffer.copyFrom (c, 0, dryTotalBuf, c, 0, n);
    abDryLoud.process (dryTotalBuf.getReadPointer (0), nch > 1 ? dryTotalBuf.getReadPointer (1) : nullptr, n);
    if (ep.bypass)
        applyAbMatch (buffer, nch, n, true, false);   // 1.0.2: level-matched A/B (no-op while MATCH is off)
    else
    {
        if (wet) removeDc (buffer, nch, n);
        processStereo (buffer, nch, n, wet);
        if (wet && on (ParamID::autoGain)) applyAutoGain (buffer, nch, n, inDb);
        else if (wet) agGain = 1.0f;
        agShownDb.store (juce::Decibels::gainToDecibels (agGain));
        if (std::abs (ep.outputDb) > 0.001f)
            buffer.applyGain (0, n, juce::Decibels::decibelsToGain (ep.outputDb));
        applyAbMatch (buffer, nch, n, false, wet);     // measures the processed output, leaves it unchanged
    }
    // 1.5.9: OUT CLIP ceiling as a true-peak guard at the very end (BS.1770 4x detection, smooth look-ahead gain).
    // Stereo, Auto Gain and Volume Out come after the SHAPER's oversampled clipper and could push the output up to
    // ~6 dB above the ceiling (CLARITY_CLIPSTUDY). Always runs its delay (constant latency); bypass and delta pass
    // through it unchanged in level.
    if (! ep.bypass)
        tpGuard.process (buffer.getArrayOfWritePointers(), nch, n, wet && sp.enabled && sp.clipOn, sp.clipDb);
    else
        tpGuard.process (buffer.getArrayOfWritePointers(), nch, n, false, 0.0f);
    capture.push (1, buffer.getReadPointer (0), nch > 1 ? buffer.getReadPointer (1) : nullptr, n);
    outMeter.measure (buffer, nch, n);
    outLoud.process (buffer.getReadPointer (0), nch > 1 ? buffer.getReadPointer (1) : nullptr, n);
}

int ClarityAudioProcessor::laneForTarget (int target, double sampleRate) noexcept
{
    // smallest power-of-two factor whose Nyquist reaches the target (44.1 kHz counts as 22 kHz)
    const double nyq[4] = { 0.0, 22000.0, 44000.0, 88000.0 };
    const double base = std::max (1.0, sampleRate * 0.5);
    int lane = 0;
    while (lane < 3 && base * (double) (1 << lane) < nyq[std::clamp (target, 0, 3)]) ++lane;
    return lane;
}

clarity::TransientParams ClarityAudioProcessor::currentTransient() const
{
    auto v = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::TransientParams t;
    t.declickOn = v (ParamID::declickOn) > 0.5f;
    t.declickAmount = v (ParamID::declickAmt);
    t.declickSens = v (ParamID::declickSens);
    return t;
}

// ---------------------------------------------------------------- stages
void ClarityAudioProcessor::processClean (juce::AudioBuffer<float>& buffer, int nch, int n, const clarity::EngineParams& ep, bool cleanOn)
{
    auto engineParams = ep;
    engineParams.outputDb = 0.0f;                 // output gain is applied at the very end
    engineParams.bypass = false;
    if (! cleanOn) engineParams.delta = false;
    const int mode = livePrepared.load() ? 0 : (int) apvts.getRawParameterValue (ParamID::resolution)->load();
    activeMode.store (mode);

    if (mode == 0)
    {
        engine.process (buffer.getArrayOfWritePointers(), nch, n, engineParams);
        padStd.process (buffer.getArrayOfWritePointers(), nch, n);
    }
    else
    {
        {
            float* lo[2] = { lowBuf.getWritePointer (0), nch > 1 ? lowBuf.getWritePointer (1) : nullptr };
            float* hi[2] = { highBuf.getWritePointer (0), nch > 1 ? highBuf.getWritePointer (1) : nullptr };
            float* const* bands[2] = { lo, hi };
            split2k.process (buffer.getArrayOfReadPointers(), nch, n, bands);
        }
        engineLow.process (lowBuf.getArrayOfWritePointers(), nch, n, engineParams);
        engineHigh.process (highBuf.getArrayOfWritePointers(), nch, n, engineParams);
        padHigh.process (highBuf.getArrayOfWritePointers(), nch, n);
        for (int c = 0; c < nch; ++c)
        {
            buffer.copyFrom (c, 0, lowBuf, c, 0, n);
            buffer.addFrom (c, 0, highBuf, c, 0, n);
        }
    }
}

void ClarityAudioProcessor::removeDc (juce::AudioBuffer<float>& buffer, int nch, int n)
{
    // automatic DC-offset removal (1 Hz, phase shift < 3 deg at 20 Hz)
    const float a = std::exp (-2.0f * juce::MathConstants<float>::pi * 1.0f / (float) getSampleRate());
    for (int c = 0; c < std::min (nch, 2); ++c)
    {
        float* d = buffer.getWritePointer (c);
        float x1 = dcX[(size_t) c], y1 = dcY[(size_t) c];
        for (int i = 0; i < n; ++i) { const float y = d[i] - x1 + a * y1; x1 = d[i]; y1 = y; d[i] = y; }
        dcX[(size_t) c] = x1; dcY[(size_t) c] = y1;
    }
}

void ClarityAudioProcessor::applyAbMatch (juce::AudioBuffer<float>& buffer, int nch, int n, bool bypass, bool wet)
{
    // 1.0.2 level-matched A/B: the bypassed (latency-aligned dry) signal gets the loudness of the processed output,
    // so a bypass comparison is not won by "louder". Processed and dry loudness: BS.1770 short-term (3 s).
    // The level is measured before the OUT CLIP guard (pure delay in bypass, ~1.2 ms: irrelevant for a 3 s window).
    if (wet)
    {
        abWetLoud.process (buffer.getReadPointer (0), nch > 1 ? buffer.getReadPointer (1) : nullptr, n);
        abWetRun += n;
        // only once the 3 s window holds processed audio only (after bypass / delta / start), and not on near-silence
        const float wl = abWetLoud.shortTerm(), dl = abDryLoud.shortTerm();
        if (abWetRun > (long long) (3.2 * getSampleRate()) && wl > abGateLufs && dl > abGateLufs)
            abOffset = juce::jlimit (-abMaxDb, abMaxDb, wl - dl);
    }
    else
        abWetRun = 0;
    abOffsetShown.store (abOffset);

    const bool match = apvts.getRawParameterValue (ParamID::abMatch)->load() > 0.5f;
    const float target = match ? juce::Decibels::decibelsToGain (abOffset) : 1.0f;
    if (! bypass)
    {
        // not heard: follow the target at once, so engaging Bypass starts at the matched level (no gain glide)
        abGain = target;
        abShownDb.store (0.0f);
        return;
    }
    if (abGain == 1.0f && target == 1.0f) { abShownDb.store (0.0f); return; }   // MATCH off: bit-exact bypass
    // smooth glide (one pole, ~60 ms) when MATCH is switched while bypassed: no zipper noise, no click
    const float k = 1.0f - std::exp (-1.0f / (0.060f * (float) getSampleRate()));
    for (int i = 0; i < n; ++i)
    {
        abGain += k * (target - abGain);
        for (int c = 0; c < nch; ++c) buffer.getWritePointer (c)[i] *= abGain;
    }
    if (std::abs (abGain - target) < 1.0e-5f) abGain = target;   // lands exactly on 1.0 when MATCH goes off
    abShownDb.store (match ? juce::Decibels::gainToDecibels (abGain) : 0.0f);
}

void ClarityAudioProcessor::applyAutoGain (juce::AudioBuffer<float>& buffer, int nch, int n, float inDb)
{
    // output level follows the (volume-in gained) input level: slow RMS (1.5 s), +-12 dB.
    // reference is time aligned: dryTotal carries exactly the plugin latency.
    auto meanSquare = [nch, n] (const juce::AudioBuffer<float>& b)
    {
        double ms = 0.0;
        for (int c = 0; c < nch; ++c) { const auto r = b.getRMSLevel (c, 0, n); ms += (double) r * r; }
        return ms / std::max (1, nch);
    };
    const double refMs = meanSquare (dryTotalBuf) * std::pow (10.0, inDb / 10.0);
    const double ms = meanSquare (buffer);
    const double k = std::exp (-(double) n / (1.5 * getSampleRate()));
    const bool listening = apvts.getRawParameterValue (ParamID::audition)->load() > 0.5f;   // bass audition: hold
    if (refMs > 1e-8 && ms > 1e-8 && ! listening)
    {
        ++agCount;   // warm start: plain running mean first, then exponential
        const double w = std::max (1.0 - k, 1.0 / (double) agCount);
        agRef += w * (refMs - agRef);
        agOut += w * (ms - agOut);
    }
    float target = agGain;
    if (agRef > 1e-7 && agOut > 1e-9)
        target = (float) std::clamp (std::sqrt (agRef / agOut), 0.25, 4.0);
    const float g0 = agGain;
    const float kk = (float) std::exp (-(double) n / (0.4 * getSampleRate()));
    agGain = target + kk * (agGain - target);
    buffer.applyGainRamp (0, n, g0, agGain);
}

clarity::StereoParams ClarityAudioProcessor::currentStereo() const
{
    auto v = [this] (const juce::String& id) { return apvts.getRawParameterValue (id)->load(); };
    clarity::StereoParams p;
    const bool live = livePrepared.load();
    p.monoHz = v (live ? ParamID::monoHzLive : ParamID::monoHz);
    const int sl = (int) v (live ? ParamID::monoSlopeLive : ParamID::monoSlope);
    p.slope = sl == 0 ? 2 : (sl == 1 ? 4 : 8);
    p.monoAmt = v (ParamID::monoAmt); p.width = v (ParamID::width);
    p.monoAll = v (ParamID::monoAll) > 0.5f; p.audition = v (ParamID::audition) > 0.5f;
    p.balance = v (ParamID::balance);
    p.midDb = v (ParamID::midVol); p.sideDb = v (ParamID::sideVol);
    static constexpr float airHzTab[6] = { 2500.0f, 5000.0f, 10000.0f, 15000.0f, 20000.0f, 40000.0f };
    p.airHz = airHzTab[juce::jlimit (0, 5, (int) v (ParamID::airBandHz))];
    p.airDb = v (ParamID::enhanceOn) > 0.5f ? v (ParamID::airBand) : 0.0f;
    for (int c = 0; c < 2; ++c)
    {
        auto& e = c == 0 ? p.mid : p.side;
        e.hpOn = v (ParamID::eq (c, "HpOn")) > 0.5f; e.bellOn = v (ParamID::eq (c, "BellOn")) > 0.5f; e.lpOn = v (ParamID::eq (c, "LpOn")) > 0.5f;
        e.lowCut = v (ParamID::eq (c, "LowCut"));
        e.bellFreq = v (ParamID::eq (c, "BellFreq")); e.bellGain = v (ParamID::eq (c, "BellGain")); e.bellQ = v (ParamID::eq (c, "BellQ"));
        e.highCut = v (ParamID::eq (c, "HighCut"));
    }
    return p;
}

void ClarityAudioProcessor::processStereo (juce::AudioBuffer<float>& buffer, int nch, int n, bool apply)
{
    // the analyzer tab's processing can be switched off as a whole; the air band (Resynthesis) rides along
    auto sp = currentStereo();
    if (apvts.getRawParameterValue (ParamID::stereoOn)->load() < 0.5f)
    {
        const auto air = std::make_pair (sp.airDb, sp.airHz);
        sp = {}; sp.airDb = air.first; sp.airHz = air.second;
    }
    stereo.process (buffer.getWritePointer (0), nch > 1 ? buffer.getWritePointer (1) : nullptr, n, sp, apply);
}

float ClarityAudioProcessor::reductionAt (float hz) const noexcept
{
    if (activeMode.load() == 0) return engine.reductionAt (hz);
    // crossfade the two engines around the 2 kHz split
    const float t = std::clamp ((std::log2 (std::max (hz, 1.0f)) - std::log2 (1400.0f)) / (std::log2 (2800.0f) - std::log2 (1400.0f)), 0.0f, 1.0f);
    return (1.0f - t) * engineLow.reductionAt (hz) + t * engineHigh.reductionAt (hz);
}

float ClarityAudioProcessor::maxReductionDb() const noexcept
{
    return activeMode.load() == 0 ? engine.getMaxReductionDb()
                                  : std::max (engineLow.getMaxReductionDb(), engineHigh.getMaxReductionDb());
}

int ClarityAudioProcessor::displayVersion() const noexcept
{
    int v = 0;
    (activeMode.load() == 0 ? engine : engineHigh).getDisplay (v);
    return v;
}

// ---------------------------------------------------------------- presets
const std::vector<Preset>& ClarityAudioProcessor::presets()
{
    using namespace ParamID;
    static const std::vector<Preset> list = {
        { juce::String (L"По умолчанию"), { {strength,1.0f},{detail,0.3f},{attack,5},{release,150},{bright,0},{harmonic,2.0f},{percussive,2.0f},
                       {knee,3},{transient,0.5f},{resDepth,0.5f},{resSel,0.5f},{resThr,3},{range,12},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Мерцание ИИ-вокала"), { {strength,1.4f},{detail,0.55f},{attack,4},{release,120},{bright,0.5f},{harmonic,2.6f},{percussive,1.6f},
                       {knee,2},{transient,0.4f},{resDepth,0.35f},{resSel,0.6f},{resThr,4},{range,12},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Мягкая очистка микса"), { {strength,0.7f},{detail,0.25f},{attack,8},{release,200},{bright,0.5f},{harmonic,2.2f},{percussive,2.2f},
                       {knee,4},{transient,0.7f},{resDepth,0.25f},{resSel,0.5f},{resThr,5},{range,6},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Очистка дорожки"), { {strength,1.6f},{detail,0.4f},{attack,3},{release,100},{bright,0},{harmonic,3.2f},{percussive,2.0f},
                       {knee,2},{transient,0.5f},{resDepth,0.4f},{resSel,0.5f},{resThr,3},{range,15},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Артефакты MP3"), { {strength,1.2f},{detail,0.7f},{attack,2},{release,80},{bright,1.5f},{harmonic,2.0f},{percussive,1.8f},
                       {knee,2},{transient,0.5f},{resDepth,0.2f},{resSel,0.6f},{resThr,5},{range,10},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Убрать резонансы"), { {strength,0.0f},{detail,0.3f},{attack,5},{release,150},{bright,0},{harmonic,2.0f},{percussive,2.0f},
                       {knee,3},{transient,0.5f},{resDepth,0.8f},{resSel,0.7f},{resThr,2},{range,12},{mix,1},{output,0},{sub,0},{lowHarm,0},{midHarm,0},{highHarm,0},{air,0} } },
        { juce::String (L"Восстановление Suno"), { {strength,0.9f},{detail,0.45f},{attack,5},{release,150},{bright,0},{harmonic,2.4f},{percussive,2.0f},
                       {knee,3},{transient,0.6f},{resDepth,0.35f},{resSel,0.55f},{resThr,4},{range,9},{mix,1},{output,0},
                       {sub,0.25f},{subNote,7},{lowHarm,0.2f},{midHarm,0.1f},{highHarm,0.2f},{air,0.3f},{airBand,4.0f},
                       {ParamID::sp(0,"On"),1},{ParamID::sp(0,"Curve"),3},{ParamID::sp(0,"Drive"),4},{ParamID::sp(0,"H2"),0.2f} } },
        { juce::String (L"Аналоговое движение"), { {strength,0.5f},{detail,0.35f},{resDepth,0.2f},{range,6},
                       {ParamID::bMotion(0),0.15f},{ParamID::bMotion(1),0.35f},{ParamID::bMotion(2),0.45f},{ParamID::bMotion(3),0.5f},
                       {ParamID::bSpread(2),0.25f},{ParamID::bSpread(3),0.35f},
                       {ParamID::sp(0,"On"),1},{ParamID::sp(0,"Drive"),3},{ParamID::sp(0,"H2"),0.1f},{ParamID::sp(1,"On"),1},{ParamID::sp(1,"Drive"),2},
                       {motionRate,0.3f} } },
        { juce::String (L"Живое стерео дорожек"), { {strength,1.0f},{detail,0.4f},{resDepth,0.4f},
                       {ParamID::bMotion(1),0.4f},{ParamID::bMotion(2),0.6f},{ParamID::bMotion(3),0.6f},
                       {ParamID::bSpread(1),0.3f},{ParamID::bSpread(2),0.5f},{ParamID::bSpread(3),0.5f},
                       {ParamID::sp(1,"On"),1},{ParamID::sp(1,"Curve"),3},{ParamID::sp(1,"Drive"),3},{motionRate,0.6f},{air,0.2f} } },
        // 1.4.0: metallic syllable snaps of AI vocals (artefact #7) + slightly firmer onsets (#8)
        { juce::String (L"Щелчки ИИ-вокала"), { {strength,0.8f},{detail,0.35f},{resDepth,0.3f},{range,9},
                       {declickOn,1},{declickAmt,0.8f},{declickSens,0.55f},
                       {ParamID::sp(0,"TrAtk"),0.2f},{ParamID::sp(1,"TrAtk"),0.2f},{ParamID::sp(2,"TrAtk"),0.2f} } },
    };
    return list;
}

int ClarityAudioProcessor::getNumPrograms() { return (int) presets().size(); }

const juce::String ClarityAudioProcessor::getProgramName (int index)
{
    return juce::isPositiveAndBelow (index, (int) presets().size()) ? presets()[(size_t) index].name : juce::String();
}

void ClarityAudioProcessor::setCurrentProgram (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) presets().size())) return;
    currentPreset = index;
    currentUserPreset.clear();
    // start from defaults, then apply the preset; section switches and user preferences are kept
    static const juce::StringArray keep { ParamID::bypass, ParamID::cleanOn, ParamID::enhanceOn, ParamID::motionOn,
                                          ParamID::satOn, ParamID::stereoOn, ParamID::ioLink, ParamID::autoGain,
                                          ParamID::liveMode, ParamID::abMatch };   // LIVE / A/B MATCH are working modes, not part of a sound
    for (auto* prm : getParameters())
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (prm))
            if (! keep.contains (rp->getParameterID()))
                rp->setValueNotifyingHost (rp->getDefaultValue());
    for (auto& [id, value] : presets()[(size_t) index].values)
        if (auto* prm = apvts.getParameter (id))
            prm->setValueNotifyingHost (prm->convertTo0to1 (value));
}

// ---------------------------------------------------------------- user presets
juce::File ClarityAudioProcessor::userPresetDir()
{
    const auto docs = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    const auto dir = docs.getChildFile ("EasyAudio Presets");
    // 1.0.0 rename (formerly Clarity-XL): copy the old user presets once; the old folder stays untouched
    const auto legacy = docs.getChildFile ("Clarity-XL Presets");
    if (! dir.isDirectory() && legacy.isDirectory())
        legacy.copyDirectoryTo (dir);
    return dir;
}

juce::StringArray ClarityAudioProcessor::userPresetNames() const
{
    juce::StringArray names;
    for (const auto& f : userPresetDir().findChildFiles (juce::File::findFiles, false, "*.clxpreset"))
        names.add (f.getFileNameWithoutExtension());
    names.sortNatural();
    return names;
}

static juce::String safePresetName (const juce::String& name)
{
    return juce::File::createLegalFileName (name.trim()).substring (0, 64);
}

bool ClarityAudioProcessor::saveUserPreset (const juce::String& name)
{
    const auto clean = safePresetName (name);
    if (clean.isEmpty()) return false;
    auto dir = userPresetDir();
    if (! dir.isDirectory() && ! dir.createDirectory()) return false;
    auto state = apvts.copyState();
    state.removeProperty ("uiWidth", nullptr);      // window size is not part of a sound
    state.setProperty ("presetName", clean, nullptr);
    auto xml = state.createXml();
    if (xml == nullptr || ! xml->writeTo (dir.getChildFile (clean + ".clxpreset"))) return false;
    currentUserPreset = clean;
    return true;
}

bool ClarityAudioProcessor::loadUserPreset (const juce::String& name)
{
    auto xml = juce::XmlDocument::parse (userPresetDir().getChildFile (safePresetName (name) + ".clxpreset"));
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType())) return false;
    auto tree = juce::ValueTree::fromXml (*xml);
    // keep the window size and the global bypass of the running instance
    if (apvts.state.hasProperty ("uiWidth")) tree.setProperty ("uiWidth", apvts.state.getProperty ("uiWidth"), nullptr);
    const float byp = apvts.getRawParameterValue (ParamID::bypass)->load();
    const float abm = apvts.getRawParameterValue (ParamID::abMatch)->load();
    migrateState (tree);
    apvts.replaceState (tree);
    if (auto* b = apvts.getParameter (ParamID::bypass)) b->setValueNotifyingHost (byp);
    if (auto* m = apvts.getParameter (ParamID::abMatch)) m->setValueNotifyingHost (abm);   // 1.0.2: a monitoring mode
    currentUserPreset = safePresetName (name);
    return true;
}

bool ClarityAudioProcessor::deleteUserPreset (const juce::String& name)
{
    const bool ok = userPresetDir().getChildFile (safePresetName (name) + ".clxpreset").deleteFile();
    if (ok && currentUserPreset == safePresetName (name)) currentUserPreset.clear();
    return ok;
}

juce::String ClarityAudioProcessor::currentPresetName() const
{
    return currentUserPreset.isNotEmpty() ? currentUserPreset
                                          : presets()[(size_t) juce::jlimit (0, (int) presets().size() - 1, currentPreset)].name;
}

// ---------------------------------------------------------------- state
void ClarityAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("preset", currentPreset, nullptr);
    state.setProperty ("userPreset", currentUserPreset, nullptr);
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void ClarityAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto tree = juce::ValueTree::fromXml (*xml);
            currentPreset = (int) tree.getProperty ("preset", 0);
            currentUserPreset = tree.getProperty ("userPreset", "").toString();
            migrateState (tree);
            apvts.replaceState (tree);
        }
}

// Older states -> 1.5 (redundancies removed). Only touches states saved before the parameters existed.
void ClarityAudioProcessor::migrateState (juce::ValueTree& tree)
{
    auto param = [&tree] (const juce::String& id) { return tree.getChildWithProperty ("id", id); };
    auto get = [&] (const juce::String& id, float def) { auto p = param (id); return p.isValid() ? (float) p.getProperty ("value", def) : def; };
    auto set = [&] (const juce::String& id, float v)
    {
        auto p = param (id);
        if (! p.isValid()) { p = juce::ValueTree ("PARAM"); p.setProperty ("id", id, nullptr); tree.appendChild (p, nullptr); }
        p.setProperty ("value", v, nullptr);
    };
    if (! param (ParamID::sp (0, "Harm")).isValid())   // saved before 1.5
    {
        // ASYM switch -> harmonics choice (off = odd, on = both)
        for (int b = 0; b < 3; ++b) set (ParamID::sp (b, "Harm"), get (ParamID::sp (b, "Asym"), 0.0f) > 0.5f ? 2.0f : 0.0f);
        // full-band transient shaper -> the same attack / sustain on all three bands
        if (get (ParamID::tsOn, 0.0f) > 0.5f)
        {
            const float a = get (ParamID::tsAttack, 0.0f), su = get (ParamID::tsSustain, 0.0f);
            for (int b = 0; b < 3; ++b) { set (ParamID::sp (b, "TrAtk"), a); set (ParamID::sp (b, "TrSus"), su); }
        }
        set (ParamID::tsOn, 0.0f);
    }
    if (! param (ParamID::monoHzLive).isValid())        // saved before 1.0.4
    {
        // a state saved in LIVE keeps its bass-mono filter; everything else gets the new LIVE defaults
        const bool live = get (ParamID::liveMode, 0.0f) > 0.5f;
        set (ParamID::monoHzLive, live ? get (ParamID::monoHz, 120.0f) : 60.0f);
        set (ParamID::monoSlopeLive, live ? get (ParamID::monoSlope, 1.0f) : 0.0f);
    }
}

juce::AudioProcessorEditor* ClarityAudioProcessor::createEditor()
{
    // JUCE creates these menus itself, outside the plug-in's own controls.
    // The Clearwave editor runs in a separate process with its own JUCE instance.
    if (juce::LocalisedStrings::getCurrentMappings() == nullptr)
        juce::LocalisedStrings::setCurrentMappings (new juce::LocalisedStrings (
            juce::String (LR"ru(language: Russian
countries: ru
"Cut" = "Вырезать"
"Copy" = "Скопировать"
"Paste" = "Вставить"
"Delete" = "Удалить"
"Select All" = "Выбрать всё"
"Undo" = "Отменить"
"Redo" = "Повторить"
"OK" = "ОК"
"Cancel" = "Отмена"
"Velocity-sensitive mode" = "Учитывать скорость движения"
"Rotary mode" = "Управление ручкой"
"Use circular dragging" = "По кругу"
"Use left-right dragging" = "По горизонтали"
"Use up-down dragging" = "По вертикали"
"Use left-right/up-down dragging" = "По обеим осям"
"(no choices)" = "(нет вариантов)"
)ru"), false));
    return new ClarityEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ClarityAudioProcessor(); }
