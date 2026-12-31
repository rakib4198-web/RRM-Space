#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <cmath>
#include <vector>
using namespace juce;

struct Line {
    std::vector<float> b; int w = 0;
    void prepare (int n) { b.assign ((size_t) n, 0.0f); w = 0; }
    void push (float x) { b[(size_t) w] = x; if (++w == (int) b.size()) w = 0; }
    float read (float d) const {            // d = samples ago, >= 1
        float p = (float) w - d; while (p < 0) p += (float) b.size();
        int i = (int) p; float f = p - (float) i; int n = (int) b.size();
        return b[(size_t) (i % n)] * (1 - f) + b[(size_t) ((i + 1) % n)] * f;
    }
    float allpass (float x, float d, float k) { float y = read (d), v = x + k * y; push (v); return y - k * v; }
};

class Reverb : public AudioProcessor {
public:
    AudioProcessorValueTreeState state;
    Reverb() : AudioProcessor (BusesProperties().withInput ("In", AudioChannelSet::stereo())
                                                .withOutput ("Out", AudioChannelSet::stereo())),
               state (*this, nullptr, "STATE", layout()) {}

    static AudioProcessorValueTreeState::ParameterLayout layout() {
        AudioProcessorValueTreeState::ParameterLayout l;
        auto add = [&] (const char* id, const char* name, float lo, float hi, float def, float mid = 0) {
            NormalisableRange<float> r (lo, hi);
            if (mid > 0) r.setSkewForCentre (mid);
            l.add (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, r, def));
        };
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { "space", 1 }, "Space",
               StringArray { "Studio", "Room", "Chamber", "Plate", "Hall", "Cathedral" }, 4));
        add ("decay", "Decay (s)", 0.2f, 30.0f, 2.2f, 3.0f);
        add ("pre", "Pre-delay (ms)", 0, 200, 25);
        add ("late", "Early / Late", 0, 1, 0.65f);
        add ("locut", "Low Cut (Hz)", 20, 1000, 120, 200);
        add ("hicut", "High Cut (Hz)", 1000, 20000, 9000, 6000);
        add ("mod", "Modulation", 0, 1, 0.25f);
        add ("shim", "Shimmer", 0, 1, 0);
        add ("duck", "Ducking", 0, 1, 0);
        l.add (std::make_unique<AudioParameterBool> (ParameterID { "freeze", 1 }, "Freeze", false));
        add ("mix", "Mix", 0, 1, 0.25f);
        add ("bass", "Bass Decay (x)", 0.5f, 2.0f, 1.2f);
        add ("diff", "Diffusion", 0, 1, 0.75f);
        add ("width", "Width", 0, 1.5f, 1.0f);
        return l;
    }

    void prepareToPlay (double rate, int) override {
        sr = (float) rate;
        for (auto& x : pre) x.prepare ((int) (sr * 0.5f));
        for (auto& x : fdn) x.prepare ((int) (sr * 0.25f));
        for (auto& x : ap) x.prepare ((int) (sr * 0.05f));
        shift.prepare ((int) (sr * 0.1f));
        damp.fill (0); low.fill (0); lo.fill (0); hi.fill (0);
        env = phase = shimOut = 0; lfo = 0;
        size = 1.0f;
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override {
        auto in = l.getMainInputChannelSet();
        return l.getMainOutputChannelSet() == AudioChannelSet::stereo()
            && (in == AudioChannelSet::mono() || in == AudioChannelSet::stereo());
    }

    void processBlock (AudioBuffer<float>& buf, MidiBuffer&) override {
        ScopedNoDenormals nd;
        auto get = [this] (const char* id) { return state.getRawParameterValue (id)->load(); };
        const int space = (int) get ("space");
        const float sizes[]  { 0.35f, 0.55f, 0.8f, 0.65f, 1.25f, 1.8f };
        const float diffs[]  { 0.6f, 0.8f, 1.0f, 1.4f, 1.1f, 1.3f };
        const float decay = get ("decay"), late = get ("late"), mod = get ("mod"),
                    shim = get ("shim"), duck = get ("duck"), mix = get ("mix");
        const float bass = get ("bass"), k = 0.3f + 0.4f * get ("diff"), width = get ("width");
        const bool freeze = get ("freeze") > 0.5f;
        const float preS = get ("pre") * 0.001f * sr;
        auto coef = [this] (float hz) { return 1.0f - std::exp (-MathConstants<float>::twoPi * jmin (hz, sr * 0.45f) / sr); };
        const float lc = coef (get ("locut")), hc = coef (get ("hicut")),
                    dc = coef (jmin (get ("hicut") * 1.3f, 16000.0f)), xover = coef (250.0f);
        const float ms[] { 23.3f, 29.7f, 31.9f, 37.1f, 41.1f, 43.7f, 47.9f, 53.3f, 56.9f, 59.9f, 63.1f, 67.7f, 71.3f, 73.3f, 79.1f, 83.9f };
        const float tap[] { 7.1f, 11.9f, 17.3f, 23.9f, 31.3f, 43.1f };

        const bool monoIn = getMainBusNumInputChannels() < 2;
        auto* L = buf.getWritePointer (0);
        auto* R = buf.getWritePointer (1);

        for (int n = 0; n < buf.getNumSamples(); ++n) {
            const float dry[2] { L[n], monoIn ? L[n] : R[n] };
            size += 0.0002f * (sizes[space] - size);
            lfo += 0.6f / sr; if (lfo >= 1) lfo -= 1;

            float in[2], early[2] { 0, 0 };
            for (int c = 0; c < 2; ++c) {
                pre[c].push (dry[c]);
                for (int t = 0; t < 6; ++t)
                    early[c] += pre[c].read (preS + 1 + tap[t] * (c ? 1.13f : 1.0f) * size * 0.001f * sr)
                                * ((t & 1) ? -0.35f : 0.45f) * (1.0f - 0.12f * (float) t);
                float x = pre[c].read (preS + 1);
                x = ap[c * 2].allpass (x, 0.0047f * diffs[space] * sr * (c ? 1.09f : 1.0f), k);
                in[c] = ap[c * 2 + 1].allpass (x, 0.0126f * diffs[space] * sr * (c ? 1.07f : 1.0f), k);
            }

            float v[16];
            for (int i = 0; i < 16; ++i) {
                const float len = ms[i] * 0.001f * size;
                float d = len * sr;
                if (! freeze) d += mod * 0.0006f * sr * (1.0f + std::sin (MathConstants<float>::twoPi * (lfo + (float) i / 16.0f)));
                else d = std::round (d);
                float y = fdn[i].read (d);
                if (! freeze) { damp[(size_t) i] += dc * (y - damp[(size_t) i]); y = damp[(size_t) i];
                    low[(size_t) i] += xover * (y - low[(size_t) i]);
                    const float l = low[(size_t) i];
                    y = (y - l) * std::pow (10.0f, -3.0f * len / decay) + l * std::pow (10.0f, -3.0f * len / (decay * bass)); }
                v[i] = y;
            }

            float wet[2] { 0, 0 };
            for (int i = 0; i < 16; ++i) wet[i & 1] += v[i] * ((i & 2) ? -0.25f : 0.25f);

            // octave-up shimmer: two crossfaded read heads
            shift.push ((wet[0] + wet[1]) * 0.5f);
            const float window = 0.05f * sr;
            phase -= 1.0f / window; if (phase < 0) phase += 1;
            float s = 0;
            for (float off : { 0.0f, 0.5f }) {
                float p = std::fmod (phase + off, 1.0f);
                float g = std::sin (MathConstants<float>::pi * p);
                s += g * g * shift.read (1 + p * window);
            }
            shimOut = std::tanh (s) * shim * 0.25f;

            for (int h = 1; h < 16; h *= 2)          // Hadamard mixing
                for (int i = 0; i < 16; i += h * 2)
                    for (int j = i; j < i + h; ++j) { const float a = v[j], b = v[j + h]; v[j] = a + b; v[j + h] = a - b; }
            for (int i = 0; i < 16; ++i)
                fdn[i].push (v[i] * 0.25f + (freeze ? 0.0f : (in[i & 1] + shimOut) * 0.28f));

            const float level = jmax (std::abs (dry[0]), std::abs (dry[1]));
            env += (level > env ? 0.01f : 0.0002f) * (level - env);
            const float gain = 1.0f - duck * jmin (1.0f, env * 4.0f);

            const float mid = 0.5f * (wet[0] + wet[1]), side = 0.5f * (wet[0] - wet[1]) * width;
            wet[0] = mid + side; wet[1] = mid - side;
            float out[2];
            for (int c = 0; c < 2; ++c) {
                float x = early[c] * (1.0f - late) + wet[c] * late;
                lo[(size_t) c] += lc * (x - lo[(size_t) c]); x -= lo[(size_t) c];
                hi[(size_t) c] += hc * (x - hi[(size_t) c]);
                out[c] = dry[c] * (1.0f - mix) + hi[(size_t) c] * gain * mix;
            }
            L[n] = out[0]; R[n] = out[1];
        }
    }

    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "RRM Space"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 30.0; }
    static StringArray presets() { return { "Vocal Plate", "Vocal Chamber", "Intimate Room", "Concert Hall", "Cathedral", "Shimmer Pad" }; }
    int getNumPrograms() override { return 6; }
    int getCurrentProgram() override { return program; }
    const String getProgramName (int i) override { return presets()[i]; }
    void changeProgramName (int, const String&) override {}
    void setCurrentProgram (int i) override {
        program = jlimit (0, 5, i);
        const char* ids[] { "space", "decay", "pre", "late", "locut", "hicut", "mod", "shim", "bass", "diff" };
        const float v[6][10] { { 3, 1.8f, 30, .75f, 180, 10000, .2f, 0, .9f, .9f },
                               { 2, 1.5f, 22, .6f, 150, 8500, .15f, 0, 1.1f, .8f },
                               { 1, 0.7f, 8, .4f, 120, 9000, .1f, 0, 1, .7f },
                               { 4, 2.6f, 28, .65f, 80, 7500, .25f, 0, 1.3f, .75f },
                               { 5, 6.5f, 45, .8f, 100, 6000, .35f, 0, 1.4f, .85f },
                               { 4, 9, 60, .95f, 250, 8000, .6f, .6f, 1, .9f } };
        for (int n = 0; n < 10; ++n)
            if (auto* q = state.getParameter (ids[n])) q->setValueNotifyingHost (q->convertTo0to1 (v[program][n]));
    }
    void getStateInformation (MemoryBlock& m) override {
        if (auto x = state.copyState().createXml()) copyXmlToBinary (*x, m);
    }
    void setStateInformation (const void* d, int n) override {
        if (auto x = getXmlFromBinary (d, n)) state.replaceState (ValueTree::fromXml (*x));
    }
private:
    float sr = 44100, size = 1, env = 0, phase = 0, shimOut = 0, lfo = 0;
    std::array<Line, 2> pre; std::array<Line, 16> fdn; std::array<Line, 4> ap; Line shift;
    std::array<float, 16> damp {}, low {}; int program = 0; std::array<float, 2> lo {}, hi {};
};

struct Editor : AudioProcessorEditor {
    Reverb& r; ComboBox preset, space; ToggleButton freeze { "Freeze" };
    OwnedArray<Slider> knobs; OwnedArray<Label> names;
    OwnedArray<AudioProcessorValueTreeState::SliderAttachment> links;
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> spaceLink;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> freezeLink;
    Editor (Reverb& p) : AudioProcessorEditor (p), r (p) {
        getLookAndFeel().setColour (Slider::rotarySliderFillColourId, Colour (0xffd4af37));
        getLookAndFeel().setColour (Slider::thumbColourId, Colours::white);
        preset.addItemList (Reverb::presets(), 1);
        preset.setTextWhenNothingSelected ("Choose preset");
        preset.onChange = [this] { r.setCurrentProgram (preset.getSelectedItemIndex()); };
        space.addItemList ({ "Studio", "Room", "Chamber", "Plate", "Hall", "Cathedral" }, 1);
        spaceLink = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (r.state, "space", space);
        freezeLink = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (r.state, "freeze", freeze);
        for (auto* c : std::initializer_list<Component*> { &preset, &space, &freeze }) addAndMakeVisible (c);
        for (auto id : { "decay", "pre", "late", "bass", "locut", "hicut", "diff", "width", "mod", "shim", "duck", "mix" }) {
            auto* k = knobs.add (new Slider (Slider::RotaryHorizontalVerticalDrag, Slider::TextBoxBelow));
            auto* n = names.add (new Label ({}, r.state.getParameter (id)->getName (30)));
            n->setJustificationType (Justification::centred);
            addAndMakeVisible (k); addAndMakeVisible (n);
            links.add (new AudioProcessorValueTreeState::SliderAttachment (r.state, id, *k));
            k->setNumDecimalPlacesToDisplay (2);
        }
        setSize (520, 440);
    }
    void paint (Graphics& g) override {
        g.fillAll (Colour (0xff17171a));
        g.setColour (Colour (0xffd4af37)); g.setFont (22.0f);
        g.drawText ("RRM SPACE", 16, 8, 200, 30, Justification::left);
        g.setFont (12.0f);
        g.drawText ("Developed by Rakib Rafi Music", getLocalBounds().removeFromBottom (22), Justification::centred);
    }
    void resized() override {
        preset.setBounds (16, 46, 200, 26); space.setBounds (228, 46, 160, 26); freeze.setBounds (404, 46, 100, 26);
        for (int i = 0; i < knobs.size(); ++i) {
            const int x = 12 + (i % 4) * 124, y = 84 + (i / 4) * 110;
            names[i]->setBounds (x, y, 124, 18); knobs[i]->setBounds (x, y + 18, 124, 90);
        }
    }
};
AudioProcessorEditor* Reverb::createEditor() { return new Editor (*this); }

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Reverb(); }
