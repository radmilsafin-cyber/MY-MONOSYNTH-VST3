#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;

static AudioProcessorValueTreeState::ParameterLayout layout()
{
    AudioProcessorValueTreeState::ParameterLayout l;
    auto knob = [&](const char* id, float lo, float hi, float def, float skew = 1.0f) {
        l.add(std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, id,
              NormalisableRange<float>(lo, hi, 0.001f, skew), def));
    };
    auto sw = [&](const char* id, StringArray items, int def) {
        l.add(std::make_unique<AudioParameterChoice>(ParameterID{id, 1}, id, items, def));
    };
    StringArray waves {"TRI", "SAW", "SQR", "PULSE"};
    sw("octave", {"32'", "16'", "8'", "4'"}, 1);
    sw("wave1", waves, 1); sw("wave2", waves, 2);
    sw("lfoWave", {"TRI", "SQR", "S&H"}, 0);
    knob("semi", -12, 12, 0); knob("detune", -50, 50, 7);
    knob("mix1", 0, 1, 0.8f); knob("mix2", 0, 1, 0.6f); knob("sub", 0, 1, 0.3f); knob("noise", 0, 1, 0);
    knob("glide", 0, 1, 0.05f, 0.5f); knob("volume", 0, 1, 0.6f);
    knob("hpf", 20, 2000, 20, 0.3f); knob("cutoff", 30, 16000, 900, 0.3f);
    knob("reso", 0, 1, 0.35f); knob("drive", 1, 5, 1.5f);
    knob("envAmt", 0, 6, 3); knob("keyTrk", 0, 1, 0.5f);
    knob("fA", 0.001f, 5, 0.005f, 0.3f); knob("fD", 0.005f, 5, 0.35f, 0.3f);
    knob("fS", 0, 1, 0.2f); knob("fR", 0.005f, 5, 0.3f, 0.3f);
    knob("aA", 0.001f, 5, 0.005f, 0.3f); knob("aD", 0.005f, 5, 0.3f, 0.3f);
    knob("aS", 0, 1, 0.8f); knob("aR", 0.005f, 5, 0.2f, 0.3f);
    knob("rate", 0.05f, 30, 5, 0.4f); knob("lfoPitch", 0, 12, 0, 0.4f); knob("lfoCut", 0, 4, 0);
    l.add(std::make_unique<AudioParameterBool>(ParameterID{"legato", 1}, "legato", true));
    return l;
}

// сглаживание ступенек осцилляторов (PolyBLEP)
static float blep(float t, float dt)
{
    if (t < dt)     { t /= dt;             return t + t - t * t - 1.0f; }
    if (t > 1 - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
static float osc(int wave, float p, float dt)
{
    if (wave == 0) return 4.0f * std::abs(p - 0.5f) - 1.0f;
    if (wave == 1) return 2.0f * p - 1.0f - blep(p, dt);
    float w = wave == 2 ? 0.5f : 0.25f;
    return (p < w ? 1.0f : -1.0f) + blep(p, dt) - blep(std::fmod(p + 1.0f - w, 1.0f), dt);
}

struct Synth : AudioProcessor
{
    AudioProcessorValueTreeState state { *this, nullptr, "STATE", layout() };
    MidiKeyboardState keys;
    Array<int> held;
    ADSR amp, filt;
    Random rnd;
    float sr = 44100, pitch = 48, target = 48, bend = 0, wheel = 0;
    float p1 = 0, p2 = 0, pSub = 0, pLfo = 0, sh = 0, hp = 0, z[4] {};
    bool pedal = false;

    Synth() : AudioProcessor(BusesProperties().withOutput("Out", AudioChannelSet::stereo(), true)) {}

    float get(const char* id) const { return state.getRawParameterValue(id)->load(); }

    void release() { amp.noteOff(); filt.noteOff(); }

    void handle(const MidiMessage& m)
    {
        if (m.isNoteOn())
        {
            bool retrig = held.isEmpty() || get("legato") < 0.5f;
            held.removeAllInstancesOf(m.getNoteNumber());
            held.add(m.getNoteNumber());
            target = (float) m.getNoteNumber();
            if (retrig) { amp.noteOn(); filt.noteOn(); }
        }
        else if (m.isNoteOff())
        {
            held.removeAllInstancesOf(m.getNoteNumber());
            if (! held.isEmpty()) target = (float) held.getLast();
            else if (! pedal) release();
        }
        else if (m.isPitchWheel()) bend = (m.getPitchWheelValue() - 8192) / 4096.0f;
        else if (m.isController() && m.getControllerNumber() == 1) wheel = m.getControllerValue() / 127.0f;
        else if (m.isController() && m.getControllerNumber() == 64)
        {
            pedal = m.getControllerValue() >= 64;
            if (! pedal && held.isEmpty()) release();
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff()) { held.clear(); pedal = false; release(); }
    }

    void prepareToPlay(double rate, int) override
    {
        sr = (float) rate;
        amp.setSampleRate(rate); filt.setSampleRate(rate);
        amp.reset(); filt.reset(); held.clear(); keys.reset();
        hp = 0; for (auto& s : z) s = 0;
    }
    void releaseResources() override {}

    using AudioProcessor::processBlock;
    void processBlock(AudioBuffer<float>& buf, MidiBuffer& midi) override
    {
        ScopedNoDenormals nd;
        const int n = buf.getNumSamples();
        keys.processNextMidiBuffer(midi, 0, n, true);
        buf.clear();

        amp.setParameters({get("aA"), get("aD"), get("aS"), get("aR")});
        filt.setParameters({get("fA"), get("fD"), get("fS"), get("fR")});
        const int oct = 12 * ((int) get("octave") - 1), w1 = (int) get("wave1"),
                  w2 = (int) get("wave2"), lw = (int) get("lfoWave");
        const float semi = std::round(get("semi")) + get("detune") / 100.0f;
        const float m1 = get("mix1"), m2 = get("mix2"), ms = get("sub"), mn = get("noise");
        const float gl = get("glide"), glide = gl < 0.002f ? 1.0f : 1.0f - std::exp(-1.0f / (gl * 0.3f * sr));
        const float cut = get("cutoff"), k = get("reso") * 4.2f, drive = get("drive");
        const float envAmt = get("envAmt"), trk = get("keyTrk"), rate = get("rate");
        const float lp = get("lfoPitch"), lc = get("lfoCut"), vol = get("volume");
        const float hpA = 1.0f - std::exp(-MathConstants<float>::twoPi * get("hpf") / sr);

        auto it = midi.begin();
        for (int i = 0; i < n; ++i)
        {
            while (it != midi.end() && (*it).samplePosition <= i) { handle((*it).getMessage()); ++it; }

            pLfo += rate / sr;
            if (pLfo >= 1) { pLfo -= 1; sh = rnd.nextFloat() * 2 - 1; }
            float lfo = lw == 0 ? osc(0, pLfo, 0) : lw == 1 ? (pLfo < 0.5f ? 1.0f : -1.0f) : sh;

            pitch += (target - pitch) * glide;
            float note = pitch + oct + bend + lfo * (lp + wheel);
            float d1 = jmin(0.45f, 440.0f * std::pow(2.0f, (note - 69) / 12.0f) / sr);
            float d2 = jmin(0.45f, d1 * std::pow(2.0f, semi / 12.0f));
            p1 += d1; p1 -= std::floor(p1);
            p2 += d2; p2 -= std::floor(p2);
            pSub += d1 * 0.5f; pSub -= std::floor(pSub);

            float x = 0.5f * (m1 * osc(w1, p1, d1) + m2 * osc(w2, p2, d2)
                    + ms * osc(2, pSub, d1 * 0.5f) + mn * (rnd.nextFloat() * 2 - 1));

            // 4-полюсный лестничный фильтр с насыщением
            float fe = filt.getNextSample();
            float fc = cut * std::pow(2.0f, fe * envAmt + lfo * lc + trk * (pitch - 48) / 12.0f);
            float g = std::tan(MathConstants<float>::pi * jlimit(20.0f, sr * 0.45f, fc) / sr);
            float G = g / (1 + g);
            float S = (G*G*G*z[0] + G*G*z[1] + G*z[2] + z[3]) / (1 + g);
            float u = std::tanh((x * drive * (1 + 0.3f * k) - k * S) / (1 + k * G*G*G*G));
            for (auto& s : z) { float v = (u - s) * G; u = v + s; s = u + v; }

            hp += hpA * (u - hp);
            float out = (u - hp) * amp.getNextSample() * vol;
            for (int ch = 0; ch < buf.getNumChannels(); ++ch) buf.setSample(ch, i, out);
        }
    }

    const String getName() const override { return SYNTH_NAME; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 5.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    bool hasEditor() const override { return true; }
    AudioProcessorEditor* createEditor() override;
    void getStateInformation(MemoryBlock& d) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary(*xml, d);
    }
    void setStateInformation(const void* d, int size) override
    {
        if (auto xml = getXmlFromBinary(d, size)) state.replaceState(ValueTree::fromXml(*xml));
    }
};

const Colour cream(0xffe9dfc4), amber(0xffe8902c), panel(0xff1d1f22);

struct Vintage : LookAndFeel_V4
{
    Vintage()
    {
        setColour(Slider::textBoxTextColourId, amber);
        setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    }
    void drawRotarySlider(Graphics& g, int x, int y, int w, int h, float pos,
                          float a0, float a1, Slider&) override
    {
        auto c = Rectangle<int>(x, y, w, h).toFloat().getCentre();
        float r = jmin(w, h) * 0.5f - 7;
        g.setColour(cream.withAlpha(0.7f));
        for (int i = 0; i <= 10; ++i)
        {
            float a = a0 + (a1 - a0) * i / 10.0f;
            g.drawLine({c.getPointOnCircumference(r + 2, a), c.getPointOnCircumference(r + 6, a)}, 1.2f);
        }
        g.setGradientFill({Colour(0xff4a4a4a), c.x - r, c.y - r, Colour(0xff050505), c.x + r, c.y + r, false});
        g.fillEllipse(c.x - r, c.y - r, 2 * r, 2 * r);
        float cap = r * 0.68f;
        g.setGradientFill({Colour(0xffdddddd), c.x, c.y - cap, Colour(0xff77797c), c.x, c.y + cap, false});
        g.fillEllipse(c.x - cap, c.y - cap, 2 * cap, 2 * cap);
        float a = a0 + (a1 - a0) * pos;
        g.setColour(Colours::black);
        g.drawLine({c.getPointOnCircumference(r * 0.2f, a), c.getPointOnCircumference(r * 0.95f, a)}, 3.5f);
    }
    void drawToggleButton(Graphics& g, ToggleButton& b, bool, bool) override
    {
        bool on = b.getToggleState();
        auto r = b.getLocalBounds().toFloat().reduced(22, 14);
        g.setColour(on ? amber : Colour(0xff5a3a20));
        g.fillEllipse(r.getCentreX() - 5, r.getY(), 10, 10);
        r.removeFromTop(18);
        g.setColour(on ? cream.darker(0.2f) : cream);
        g.fillRoundedRectangle(r.translated(0, on ? 3.0f : 0.0f), 4);
        g.setColour(Colours::black);
        g.drawText(on ? "ON" : "OFF", r, Justification::centred);
    }
};

struct Editor : AudioProcessorEditor
{
    Vintage look;
    MidiKeyboardComponent kb;
    OwnedArray<Slider> knobs;
    OwnedArray<Label> labels;
    OwnedArray<AudioProcessorValueTreeState::SliderAttachment> links;
    ToggleButton legato;
    AudioProcessorValueTreeState::ButtonAttachment legatoLink;

    Editor(Synth& s) : AudioProcessorEditor(s), kb(s.keys, MidiKeyboardComponent::horizontalKeyboard),
                       legatoLink(s.state, "legato", legato)
    {
        setLookAndFeel(&look);
        const char* rows[3][11][2] = {
          {{"octave","OCTAVE"},{"wave1","WAVE 1"},{"wave2","WAVE 2"},{"semi","SEMI"},{"detune","DETUNE"},
           {"mix1","OSC 1"},{"mix2","OSC 2"},{"sub","SUB"},{"noise","NOISE"},{"glide","GLIDE"},{"volume","VOLUME"}},
          {{"hpf","HIGH PASS"},{"cutoff","CUTOFF"},{"reso","RESONANCE"},{"drive","DRIVE"},{"envAmt","ENV AMT"},
           {"keyTrk","KEY TRACK"},{"fA","ATTACK"},{"fD","DECAY"},{"fS","SUSTAIN"},{"fR","RELEASE"}},
          {{"lfoWave","WAVE"},{"rate","RATE"},{"lfoPitch","PITCH"},{"lfoCut","FILTER"},
           {"aA","ATTACK"},{"aD","DECAY"},{"aS","SUSTAIN"},{"aR","RELEASE"}}};
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 11; ++col)
            {
                if (rows[row][col][0] == nullptr) continue;
                auto* k = knobs.add(new Slider(Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow));
                k->setTextBoxStyle(Slider::TextBoxBelow, false, 64, 16);
                links.add(new AudioProcessorValueTreeState::SliderAttachment(s.state, rows[row][col][0], *k));
                k->setNumDecimalPlacesToDisplay(2);
                k->setBounds(40 + col * 90, 82 + row * 120, 90, 86);
                addAndMakeVisible(k);
                auto* l = labels.add(new Label({}, rows[row][col][1]));
                l->setJustificationType(Justification::centred);
                l->setColour(Label::textColourId, cream);
                l->setFont(FontOptions(12.0f, Font::bold));
                l->setBounds(40 + col * 90, 166 + row * 120, 90, 16);
                addAndMakeVisible(l);
            }
        legato.setBounds(40 + 8 * 90, 322, 90, 80);
        legato.setTitle("Legato");
        addAndMakeVisible(legato);
        kb.setAvailableRange(36, 96);
        kb.setKeyWidth(990.0f / 36.0f);
        kb.setBounds(40, 424, 990, 96);
        addAndMakeVisible(kb);
        setSize(1070, 530);
    }
    ~Editor() override { setLookAndFeel(nullptr); }

    void paint(Graphics& g) override
    {
        g.fillAll(panel);
        for (int x : {0, getWidth() - 34})   // деревянные боковины
        {
            g.setGradientFill({Colour(0xff7a4522), (float) x, 0, Colour(0xff3d1f0e), x + 34.0f, 0, false});
            g.fillRect(x, 0, 34, getHeight());
        }
        g.setColour(cream);
        g.setFont(FontOptions(30.0f, Font::bold | Font::italic));
        g.drawText(SYNTH_NAME, 46, 8, 600, 40, Justification::centredLeft);
        g.setFont(FontOptions(13.0f));
        g.drawText("monophonic analog-style synthesizer", 530, 8, 494, 40, Justification::centredRight);
        auto box = [&](int col, int row, int span, const char* name) {
            Rectangle<int> r(42 + col * 90, 56 + row * 120, span * 90 - 4, 130 - 14);
            g.setColour(cream.withAlpha(0.35f)); g.drawRoundedRectangle(r.toFloat(), 4, 1);
            g.setColour(amber); g.setFont(FontOptions(13.0f, Font::bold));
            g.drawText(name, r.removeFromTop(24), Justification::centred);
        };
        box(0, 0, 5, "OSCILLATORS"); box(5, 0, 4, "MIXER"); box(9, 0, 2, "OUTPUT");
        box(0, 1, 6, "FILTER"); box(6, 1, 4, "FILTER ENVELOPE");
        box(0, 2, 4, "LFO"); box(4, 2, 4, "AMP ENVELOPE"); box(8, 2, 1, "LEGATO");
    }
};

AudioProcessorEditor* Synth::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Synth(); }
