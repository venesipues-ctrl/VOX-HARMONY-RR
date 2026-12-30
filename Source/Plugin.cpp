#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "Dsp.h"

using APVTS = juce::AudioProcessorValueTreeState;
static juce::String id (const char* base, int i) { return base + juce::String (i); }
static const juce::StringArray intervalNames { "8va abajo","6ta abajo","5ta abajo","4ta abajo","3ra abajo","Unisono",
                                               "3ra arriba","4ta arriba","5ta arriba","6ta arriba","7ma arriba","8va arriba" };
static const juce::StringArray keyNames { "Do","Do#","Re","Re#","Mi","Fa","Fa#","Sol","Sol#","La","La#","Si" };
static const juce::StringArray scaleNames { "Mayor","Menor","Menor armonica","Mixolidia","Dorica" };
static const juce::StringArray modeNames { "SCALE HARMONY","INTERVALO FIJO" };

static APVTS::ParameterLayout layout()
{
    APVTS::ParameterLayout l;
    auto flt = [&] (const juce::String& i, float lo, float hi, float def) {
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { i, 1 }, i, juce::NormalisableRange<float> (lo, hi, 0.1f), def)); };
    auto tog = [&] (const juce::String& i, bool def) {
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { i, 1 }, i, def)); };
    auto cho = [&] (const juce::String& i, const juce::StringArray& s, int def) {
        l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { i, 1 }, i, s, def)); };
    const int defIv[4] = { 6, 8, 4, 0 };
    flt ("leadVol", -48, 12, 0); tog ("leadOn", true);
    for (int i = 0; i < 4; ++i) {
        flt (id ("vol", i), -48, 12, -6); flt (id ("throat", i), -6, 6, 0);
        cho (id ("iv", i), intervalNames, defIv[i]); tog (id ("on", i), true); tog (id ("choir", i), false);
    }
    flt ("choirAmt", 0, 100, 70); flt ("choirVoices", 2, 8, 8); flt ("humanize", 0, 100, 60); flt ("output", -24, 12, 0);
    cho ("key", keyNames, 0); cho ("scale", scaleNames, 0); cho ("mode", modeNames, 0);
    tog ("power", true); tog ("bypass", false);
    return l;
}

class Proc : public juce::AudioProcessor
{
public:
    APVTS apvts { *this, nullptr, "STATE", layout() };
    std::atomic<float> inPeak { 0 }, outPeak { 0 };

    Proc() : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo(), true)
                                              .withOutput ("Out", juce::AudioChannelSet::stereo(), true)) {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override {
        return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (b.getMainInputChannelSet() == juce::AudioChannelSet::mono() || b.getMainInputChannelSet() == juce::AudioChannelSet::stereo()); }

    void prepareToPlay (double rate, int) override {
        sr = (float) rate; engine.prepare (rate); setLatencySamples (engine.latency);
        for (auto& d : choir) d.assign (vh::N, 0.0f);
        pos = 0; wet = 0;
    }
    void releaseResources() override {}
    float p (const juce::String& i) const { return apvts.getRawParameterValue (i)->load(); }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals nd;
        const bool active = p ("power") > 0.5f && p ("bypass") < 0.5f;
        engine.key = (int) p ("key"); engine.scale = (int) p ("scale"); engine.fixedMode = p ("mode") > 0.5f;
        engine.humanize = p ("humanize") / 100.0f;
        float gain[4]; bool ch[4];
        for (int i = 0; i < 4; ++i) {
            engine.voice[(size_t) i] = { p (id ("on", i)) > 0.5f, (int) p (id ("iv", i)), p (id ("throat", i)) };
            gain[i] = engine.voice[(size_t) i].on ? juce::Decibels::decibelsToGain (p (id ("vol", i)), -48.0f) : 0.0f;
            ch[i] = p (id ("choir", i)) > 0.5f;
        }
        const float lead = p ("leadOn") > 0.5f ? juce::Decibels::decibelsToGain (p ("leadVol"), -48.0f) : 0.0f;
        const float out = juce::Decibels::decibelsToGain (p ("output"));
        const float amt = p ("choirAmt") / 100.0f;
        const int voices = juce::roundToInt (p ("choirVoices"));
        const float pan[4] = { -0.6f, 0.6f, -0.3f, 0.3f };
        const bool stereoIn = getTotalNumInputChannels() > 1;
        auto* L = buf.getWritePointer (0);
        auto* R = buf.getWritePointer (1);
        float ip = 0, op = 0;

        for (int s = 0; s < buf.getNumSamples(); ++s) {
            const float x = stereoIn ? 0.5f * (L[s] + R[s]) : L[s];
            float h[4];
            const float dry = engine.process (x, h);
            wet += 0.002f * ((active ? 1.0f : 0.0f) - wet);
            float l = 0, r = 0;
            for (int i = 0; i < 4; ++i) {
                const float v = h[i] * gain[i];
                l += v * std::sqrt (0.5f * (1 - pan[i])); r += v * std::sqrt (0.5f * (1 + pan[i]));
                auto& d = choir[(size_t) i];
                d[(size_t) (pos & vh::M)] = v;
                if (! ch[i]) continue;
                const float norm = amt * 0.8f / std::sqrt ((float) voices);
                for (int k = 0; k < voices; ++k) {      // copias con retardo móvil
                    const float ms = 11.0f + 3.7f * (float) k + 1.3f * (float) i
                                   + 2.2f * std::sin (phase * (0.13f + 0.047f * (float) k) + (float) (k * 2 + i));
                    const float rd = (float) (pos + vh::N) - ms * 0.001f * sr;
                    const int a = (int) rd; const float fr = rd - (float) a;
                    const float c = norm * (d[(size_t) (a & vh::M)] * (1 - fr) + d[(size_t) ((a + 1) & vh::M)] * fr);
                    (k % 2 ? r : l) += c;
                }
            }
            const float mixL = (dry * lead + l) * out, mixR = (dry * lead + r) * out;
            L[s] = juce::jlimit (-1.0f, 1.0f, dry + wet * (mixL - dry));
            R[s] = juce::jlimit (-1.0f, 1.0f, dry + wet * (mixR - dry));
            ip = std::max (ip, std::abs (x)); op = std::max (op, std::max (std::abs (L[s]), std::abs (R[s])));
            pos = (pos + 1) & vh::M;
            phase += 2.0f * vh::PI / sr;
            if (phase > 2000.0f * vh::PI) phase -= 2000.0f * vh::PI;
        }
        inPeak = std::max (ip, inPeak.load() * 0.85f); outPeak = std::max (op, outPeak.load() * 0.85f);
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Vox Harmony RR"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.2; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& m) override { if (auto x = apvts.copyState().createXml()) copyXmlToBinary (*x, m); }
    void setStateInformation (const void* d, int n) override {
        if (auto x = getXmlFromBinary (d, n)) apvts.replaceState (juce::ValueTree::fromXml (*x)); }
private:
    vh::Engine engine;
    std::array<std::vector<float>, 4> choir;
    int pos = 0; float sr = 48000, wet = 0, phase = 0;
};

struct Panel : juce::Component, juce::Timer
{
    Proc& proc;
    juce::OwnedArray<juce::Slider> sliders; juce::OwnedArray<juce::ComboBox> boxes; juce::OwnedArray<juce::TextButton> buttons;
    juce::OwnedArray<APVTS::SliderAttachment> sa; juce::OwnedArray<APVTS::ComboBoxAttachment> ca; juce::OwnedArray<APVTS::ButtonAttachment> ba;
    juce::OwnedArray<juce::Label> labels;
    const juce::Colour gold { 0xffd9a94a };

    void text (const juce::String& t, int x, int y, int w, juce::Colour c = juce::Colours::white, float size = 13) {
        auto* l = labels.add (new juce::Label ({}, t));
        l->setJustificationType (juce::Justification::centred); l->setColour (juce::Label::textColourId, c);
        l->setFont (juce::Font (juce::FontOptions (size, juce::Font::bold))); l->setBounds (x, y, w, (int) size + 8); addAndMakeVisible (l); }
    void knob (const juce::String& pid, const juce::String& title, int x, int y, int size, juce::Colour c, const juce::String& suffix) {
        text (title, x - 10, y - 18, size + 20);
        auto* s = sliders.add (new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow));
        s->setColour (juce::Slider::rotarySliderFillColourId, c); s->setColour (juce::Slider::thumbColourId, juce::Colours::white);
        s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
        s->setBounds (x, y, size, size + 18); addAndMakeVisible (s);
        sa.add (new APVTS::SliderAttachment (proc.apvts, pid, *s)); s->setTextValueSuffix (suffix); s->updateText(); }
    void combo (const juce::String& pid, const juce::StringArray& items, int x, int y, int w) {
        auto* b = boxes.add (new juce::ComboBox()); b->addItemList (items, 1); b->setBounds (x, y, w, 26); addAndMakeVisible (b);
        ca.add (new APVTS::ComboBoxAttachment (proc.apvts, pid, *b)); }
    void toggle (const juce::String& pid, const juce::String& t, int x, int y, int w, juce::Colour c) {
        auto* b = buttons.add (new juce::TextButton (t)); b->setClickingTogglesState (true);
        b->setColour (juce::TextButton::buttonOnColourId, c); b->setColour (juce::TextButton::textColourOnId, juce::Colours::black);
        b->setBounds (x, y, w, 28); addAndMakeVisible (b); ba.add (new APVTS::ButtonAttachment (proc.apvts, pid, *b)); }

    Panel (Proc& pr) : proc (pr)
    {
        setSize (1000, 600);
        text ("Vox Harmony RR", 250, 8, 500, gold, 32); text ("VOCAL HARMONY GENERATOR", 350, 48, 300);
        const juce::Colour cols[4] = { juce::Colour (0xffb65cf0), juce::Colour (0xff6fdc3c), juce::Colour (0xfff0a830), juce::Colour (0xff22c8d8) };
        const juce::Colour blue (0xff2aa0ff);
        text ("VOCAL PRINCIPAL", 66, 90, 140, blue);
        knob ("leadVol", "VOLUMEN", 91, 135, 90, blue, " dB"); toggle ("leadOn", "ON", 101, 385, 70, blue);
        for (int i = 0; i < 4; ++i) {
            const int x = 216 + i * 144;
            text ("ARMONIA " + juce::String (i + 1), x, 90, 134, cols[i]);
            knob (id ("vol", i), "VOLUMEN", x + 22, 135, 90, cols[i], " dB");
            knob (id ("throat", i), "GARGANTA", x + 32, 268, 70, cols[i], "");
            text ("NOTA", x, 360, 134); combo (id ("iv", i), intervalNames, x + 10, 380, 114);
            toggle (id ("on", i), "ON", x + 14, 418, 50, cols[i]); toggle (id ("choir", i), "CORO", x + 70, 418, 50, cols[i]);
        }
        text ("CORO GENERAL", 792, 90, 144, gold);
        knob ("choirAmt", "INTENSIDAD", 819, 135, 90, gold, " %"); knob ("choirVoices", "VOCES", 829, 285, 70, gold, "");
        toggle ("power", "POWER", 24, 525, 80, gold); toggle ("bypass", "BYPASS", 112, 525, 80, juce::Colours::orangered);
        text ("TONALIDAD", 210, 500, 90); combo ("key", keyNames, 210, 525, 90);
        text ("ESCALA", 310, 500, 150); combo ("scale", scaleNames, 310, 525, 150);
        text ("MODO DE ARMONIZACION", 475, 500, 200); combo ("mode", modeNames, 475, 525, 200);
        knob ("humanize", "HUMANIZE", 715, 490, 70, gold, " %"); knob ("output", "OUTPUT", 860, 490, 70, gold, " dB");
        startTimerHz (30);
    }
    void timerCallback() override { repaint (0, 80, 60, 400); repaint (940, 80, 60, 400); }
    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff101216));
        auto box = [&] (int x, int y, int w, int h) {
            g.setColour (juce::Colour (0xff1b1e24)); g.fillRoundedRectangle ((float) x, (float) y, (float) w, (float) h, 8);
            g.setColour (gold.withAlpha (0.45f)); g.drawRoundedRectangle ((float) x, (float) y, (float) w, (float) h, 8, 1.2f); };
        box (66, 84, 140, 385); for (int i = 0; i < 4; ++i) box (216 + i * 144, 84, 134, 385);
        box (792, 84, 144, 385); box (10, 478, 980, 112);
        auto meter = [&] (int x, float peak, const char* name) {
            box (x, 84, 46, 385);
            const float db = juce::Decibels::gainToDecibels (peak, -60.0f);
            const int lit = juce::roundToInt ((db + 60.0f) / 60.0f * 30.0f);
            for (int i = 0; i < 30; ++i) {
                const auto c = i > 26 ? juce::Colours::red : i > 20 ? juce::Colours::yellow : juce::Colours::limegreen;
                g.setColour (i < lit ? c : c.withAlpha (0.12f)); g.fillRect (x + 12, 440 - i * 11, 22, 8);
            }
            g.setColour (juce::Colours::white); g.setFont (13.0f); g.drawText (name, x, 90, 46, 16, juce::Justification::centred);
        };
        meter (10, proc.inPeak, "IN"); meter (944, proc.outPeak, "OUT");
    }
};

struct Editor : juce::AudioProcessorEditor
{
    Panel panel;
    Editor (Proc& p) : AudioProcessorEditor (p), panel (p) {
        addAndMakeVisible (panel); setResizable (true, true); setResizeLimits (700, 420, 1500, 900);
        getConstrainer()->setFixedAspectRatio (1000.0 / 600.0); setSize (1000, 600); }
    void resized() override { panel.setTransform (juce::AffineTransform::scale ((float) getWidth() / 1000.0f)); }
};

juce::AudioProcessorEditor* Proc::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Proc(); }
