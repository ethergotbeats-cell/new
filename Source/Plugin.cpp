#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_gui_basics/juce_gui_basics.h>

namespace
{
constexpr int N = 13;
const char* const ids[N] = {
    "HPF_FREQ", "GATE_THRESH", "DEESS_FREQ", "DEESS_AMT",
    "COMP_THRESH", "COMP_RATIO", "EQ_LOW", "EQ_MID", "EQ_HIGH",
    "REV_MIX", "OUT_GAIN", "DELAY_DIV", "DELAY_MIX"
};
const char* const names[N] = {
    "Low Cut", "Gate", "De-ess Hz", "De-ess",
    "Comp Thr", "Ratio", "Warmth", "Presence", "Air",
    "Reverb", "Output", "Delay Time", "Delay Mix"
};
const float lo[N]   = { 20,  -80, 4000, 0,  -40, 1,  -12, -12, -12, 0,  -12, 0, 0 };
const float hi[N]   = { 300,  0, 10000, 100,  0, 10,  12,  12,  12, 100, 12, 4, 0.5f };
const float step[N] = { 1,  0.5f,   50, 1, 0.5f, 0.1f, 0.1f, 0.1f, 0.1f, 1, 0.1f, 1, 0.01f };

const char* const presetNames[4] = { "POP", "RAP", "POD", "LO-FI" };
const float presets[4][N] = {
    {  95, -50, 6800, 55, -18, 4.0f, -1.0f, 2.0f,  4.0f, 18, 1.5f, 1, 0.16f },
    { 110, -44, 6200, 65, -22, 6.0f,  1.5f, 3.5f,  3.0f, 12, 2.5f, 2, 0.20f },
    {  75, -48, 5800, 45, -16, 3.5f,  3.0f, 1.0f,  1.0f,  0, 2.0f, 0, 0.00f },
    { 280, -55, 5000, 40, -24, 7.0f, -8.0f, 6.0f, -9.0f, 28, 1.0f, 3, 0.28f }
};

juce::AudioProcessorValueTreeState::ParameterLayout makeLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    for (int i = 0; i < N; ++i)
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            ids[i], names[i],
            juce::NormalisableRange<float> (lo[i], hi[i], step[i]),
            presets[0][i]));
    return layout;
}
}

//==============================================================================
class LuckyProcessor : public juce::AudioProcessor
{
public:
    LuckyProcessor()
        : AudioProcessor (BusesProperties()
                              .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          apvts (*this, nullptr, "STATE", makeLayout())
    {
        for (int i = 0; i < N; ++i)
            raw[i] = apvts.getRawParameterValue (ids[i]);
    }

    const juce::String getName() const override               { return "Lucky"; }
    bool acceptsMidi() const override                         { return false; }
    bool producesMidi() const override                        { return false; }
    double getTailLengthSeconds() const override              { return 6.0; }

    int getNumPrograms() override                             { return 4; }
    int getCurrentProgram() override                          { return currentProgram; }
    void setCurrentProgram (int index) override
    {
        if (index != currentProgram)
            applyPreset (index);
    }
    const juce::String getProgramName (int index) override
    {
        return presetNames[juce::jlimit (0, 3, index)];
    }
    void changeProgramName (int, const juce::String&) override {}

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        const auto in  = layouts.getMainInputChannelSet();
        const auto out = layouts.getMainOutputChannelSet();
        const auto mono = juce::AudioChannelSet::mono();
        const auto st   = juce::AudioChannelSet::stereo();
        return (in == mono && (out == mono || out == st)) || (in == st && out == st);
    }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override
    {
        sr = sampleRate;
        juce::dsp::ProcessSpec spec { sr, (juce::uint32) samplesPerBlock, 2 };

        for (auto* f : { &hpf, &lowShelf, &midPeak, &highShelf })
            f->prepare (spec);

        dLow.coefficients = juce::dsp::IIR::Coefficients<float>::makeLowPass (sr, 3600.0f);
        dLow.reset();

        gate.prepare (spec);
        gate.setRatio (4.0f);
        gate.setAttack (2.0f);
        gate.setRelease (120.0f);

        comp.prepare (spec);
        comp.setAttack (8.0f);
        comp.setRelease (85.0f);

        split.prepare (spec);

        for (auto* d : { &dl, &dr })
        {
            d->prepare (spec);
            d->setMaximumDelayInSamples ((int) (sr * 2.0) + 1);
            d->reset();
        }

        conv.loadImpulseResponse (makeIR(), sr,
                                  juce::dsp::Convolution::Stereo::yes,
                                  juce::dsp::Convolution::Trim::no,
                                  juce::dsp::Convolution::Normalise::no);
        conv.prepare (spec);

        wet.setSize (2, samplesPerBlock);
        verb.setSize (2, samplesPerBlock);

        env = 0.0f;
        delaySamples.reset (sr, 0.08);
        delaySamples.setCurrentAndTargetValue ((float) (sr * 0.375));
        outGain.reset (sr, 0.02);
    }

    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;

        const int n    = buffer.getNumSamples();
        const int ins  = getTotalNumInputChannels();
        const int outs = getTotalNumOutputChannels();

        float p[N];
        for (int i = 0; i < N; ++i)
            p[i] = raw[i]->load();

        wet.setSize (2, n, false, false, true);
        verb.setSize (2, n, false, false, true);

        for (int c = 0; c < 2; ++c)
            wet.copyFrom (c, 0, buffer, juce::jmin (c, ins - 1), 0, n);

        using Coeffs = juce::dsp::IIR::ArrayCoefficients<float>;
        auto dbToGain = [] (float db) { return juce::Decibels::decibelsToGain (db); };

        *hpf.state       = Coeffs::makeHighPass   (sr, p[0]);
        *lowShelf.state  = Coeffs::makeLowShelf   (sr, 200.0f, 0.707f, dbToGain (p[6]));
        *midPeak.state   = Coeffs::makePeakFilter (sr, 3000.0f, 1.2f,  dbToGain (p[7]));
        *highShelf.state = Coeffs::makeHighShelf  (sr, 10000.0f, 0.707f, dbToGain (p[8]));

        gate.setThreshold (p[1]);
        comp.setThreshold (p[4]);
        comp.setRatio (p[5]);
        split.setCutoffFrequency (p[2]);

        juce::dsp::AudioBlock<float> block (wet);
        juce::dsp::ProcessContextReplacing<float> ctx (block);

        hpf.process (ctx);
        gate.process (ctx);

        const float amt = p[3] / 100.0f;
        const float rel = std::exp (-1.0f / (0.06f * (float) sr));

        for (int i = 0; i < n; ++i)
        {
            float lows[2], highs[2];
            for (int c = 0; c < 2; ++c)
                split.processSample (c, wet.getSample (c, i), lows[c], highs[c]);

            env = juce::jmax (std::abs (highs[0]), std::abs (highs[1]), env * rel);
            const float over = juce::jmax (0.0f, juce::Decibels::gainToDecibels (env) + 30.0f);
            const float red  = dbToGain (-juce::jmin (12.0f, over) * amt);

            for (int c = 0; c < 2; ++c)
                wet.setSample (c, i, lows[c] + highs[c] * red);
        }

        comp.process (ctx);
        wet.applyGain (dbToGain (-p[4] * (1.0f - 1.0f / p[5]) * 0.5f));

        lowShelf.process (ctx);
        midPeak.process (ctx);
        highShelf.process (ctx);

        double bpm = 120.0;
        if (auto* ph = getPlayHead())
        {
            juce::AudioPlayHead::CurrentPositionInfo pos;
            if (ph->getCurrentPosition (pos) && pos.bpm > 0.0)
                bpm = pos.bpm;
        }

        const float mults[5] = { 1.0f, 0.75f, 0.5f, 1.0f / 3.0f, 0.25f };
        const int divIndex = juce::jlimit (0, 4, juce::roundToInt (p[11]));
        delaySamples.setTargetValue ((float) (juce::jmin (2.0, 60.0 / bpm * (double) mults[divIndex]) * sr));

        const float norm = 1.0f / std::tanh (1.45f);
        const float mix  = p[12];

        for (int i = 0; i < n; ++i)
        {
            float x[2];
            for (int c = 0; c < 2; ++c)
                x[c] = std::tanh (juce::jlimit (-1.0f, 1.0f, wet.getSample (c, i)) * 1.45f) * norm;

            const float d = delaySamples.getNextValue();
            const float l = dl.popSample (0, d);
            const float r = dr.popSample (0, d);

            dr.pushSample (0, dLow.processSample (l) * 0.32f);
            dl.pushSample (0, 0.5f * (x[0] + x[1]) + r * 0.32f);

            wet.setSample (0, i, x[0] * (1.0f - mix * 0.4f) + l * mix);
            wet.setSample (1, i, x[1] * (1.0f - mix * 0.4f) + r * mix);
        }

        const float rv = p[9] / 100.0f;
        for (int c = 0; c < 2; ++c)
            verb.copyFrom (c, 0, wet, c, 0, n);

        juce::dsp::AudioBlock<float> vb (verb);
        conv.process (juce::dsp::ProcessContextReplacing<float> (vb));

        for (int c = 0; c < 2; ++c)
        {
            wet.applyGain (c, 0, n, 1.0f - rv * 0.45f);
            wet.addFrom (c, 0, verb, c, 0, n, rv);
        }

        outGain.setTargetValue (dbToGain (p[10]));
        outGain.applyGain (wet, n);

        if (outs == 1)
        {
            buffer.copyFrom (0, 0, wet, 0, 0, n);
            buffer.addFrom  (0, 0, wet, 1, 0, n);
            buffer.applyGain (0.5f);
        }
        else
        {
            for (int c = 0; c < 2; ++c)
                buffer.copyFrom (c, 0, wet, c, 0, n);
        }
    }

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    void getStateInformation (juce::MemoryBlock& destData) override
    {
        if (auto xml = apvts.copyState().createXml())
            copyXmlToBinary (*xml, destData);
    }

    void setStateInformation (const void* data, int sizeInBytes) override
    {
        if (auto xml = getXmlFromBinary (data, sizeInBytes))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
    }

    void applyPreset (int index)
    {
        if (index < 0 || index > 3)
            return;
        currentProgram = index;
        for (int i = 0; i < N; ++i)
        {
            if (auto* param = apvts.getParameter (ids[i]))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 (presets[index][i]));
                param->endChangeGesture();
            }
        }
    }

    juce::AudioProcessorValueTreeState apvts;

private:
    juce::AudioBuffer<float> makeIR() const
    {
        const int len = (int) (sr * 1.6);
        juce::AudioBuffer<float> ir (2, len);
        juce::Random rng (422);
        double power = 0.0;

        for (int c = 0; c < 2; ++c)
        {
            float lp = 0.0f;
            for (int i = 0; i < len; ++i)
            {
                lp += 0.45f * (rng.nextFloat() * 2.0f - 1.0f - lp);
                const float v = lp * std::pow (1.0f - (float) i / (float) len, 2.6f);
                ir.setSample (c, i, v);
                power += (double) v * (double) v;
            }
        }
        ir.applyGain ((float) (0.00125 / std::sqrt (power / (2.0 * len)) * 44100.0 / sr));
        return ir;
    }

    using Filter = juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>,
                                                  juce::dsp::IIR::Coefficients<float>>;

    std::atomic<float>* raw[N] {};
    double sr = 44100.0;
    int currentProgram = 0;
    float env = 0.0f;

    Filter hpf, lowShelf, midPeak, highShelf;
    juce::dsp::IIR::Filter<float> dLow;
    juce::dsp::NoiseGate<float> gate;
    juce::dsp::Compressor<float> comp;
    juce::dsp::LinkwitzRileyFilter<float> split;
    juce::dsp::DelayLine<float> dl, dr;
    juce::dsp::Convolution conv;
    juce::AudioBuffer<float> wet, verb;
    juce::SmoothedValue<float> delaySamples, outGain;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LuckyProcessor)
};

//==============================================================================
class ChromeMirrorLookAndFeel : public juce::LookAndFeel_V4
{
public:
    ChromeMirrorLookAndFeel()
    {
        setColour (juce::Slider::textBoxTextColourId, juce::Colour (0xfff8fafc));
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colour (0xff0b0f19));
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colour (0xff38bdf8));
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff0f172a));
        setColour (juce::ComboBox::outlineColourId, juce::Colour (0xff38bdf8));
        setColour (juce::ComboBox::textColourId, juce::Colour (0xfff8fafc));
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float rotaryStartAngle, float rotaryEndAngle,
                           juce::Slider&) override
    {
        auto bounds = juce::Rectangle<float> (static_cast<float> (x), static_cast<float> (y),
                                              static_cast<float> (width), static_cast<float> (height)).reduced (4.0f);
        auto radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        auto cx = bounds.getCentreX();
        auto cy = bounds.getCentreY();
        auto angle = rotaryStartAngle + sliderPos * (rotaryEndAngle - rotaryStartAngle);

        // Scale ticks (neon blue/purple active arc)
        const int numTicks = 11;
        for (int i = 0; i < numTicks; ++i)
        {
            float t = static_cast<float> (i) / static_cast<float> (numTicks - 1);
            float tickAngle = rotaryStartAngle + t * (rotaryEndAngle - rotaryStartAngle);
            float rInner = radius + 1.0f;
            float rOuter = radius + (i % 5 == 0 ? 6.0f : 4.0f);
            juce::Line<float> tick (
                cx + std::sin (tickAngle) * rInner, cy - std::cos (tickAngle) * rInner,
                cx + std::sin (tickAngle) * rOuter, cy - std::cos (tickAngle) * rOuter);
            g.setColour (t <= sliderPos ? juce::Colour (0xff38bdf8).interpolatedWith (juce::Colour (0xffa855f7), t)
                                        : juce::Colour (0xff475569));
            g.drawLine (tick, i % 5 == 0 ? 1.8f : 1.1f);
        }

        // Drop shadow
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillEllipse (cx - radius + 2.0f, cy - radius + 4.0f, radius * 2.0f, radius * 2.0f);

        // Outer polished chrome bezel
        juce::ColourGradient bezel (
            juce::Colour (0xfff8fafc), cx - radius, cy - radius,
            juce::Colour (0xff334155), cx + radius, cy + radius, false);
        g.setGradientFill (bezel);
        g.fillEllipse (cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

        // Dark recessed groove
        auto grooveR = radius * 0.88f;
        g.setColour (juce::Colour (0xff0f172a));
        g.fillEllipse (cx - grooveR, cy - grooveR, grooveR * 2.0f, grooveR * 2.0f);

        // Mirror-chrome knob cap
        auto capR = radius * 0.78f;
        juce::ColourGradient capGrad (
            juce::Colour (0xffffffff), cx - capR * 0.7f, cy - capR * 0.7f,
            juce::Colour (0xff1e293b), cx + capR * 0.9f, cy + capR * 0.9f, true);
        capGrad.addColour (0.45, juce::Colour (0xffcbd5e1));
        capGrad.addColour (0.55, juce::Colour (0xff475569));
        g.setGradientFill (capGrad);
        g.fillEllipse (cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

        // Neon blue/purple indicator pointer
        juce::Path p;
        auto pointerLen = capR * 0.86f;
        p.addRoundedRectangle (-1.8f, -pointerLen, 3.6f, pointerLen * 0.58f, 1.2f);
        p.applyTransform (juce::AffineTransform::rotation (angle).translated (cx, cy));
        g.setColour (juce::Colour (0xff38bdf8));
        g.fillPath (p);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour&, bool isHighlighted, bool isDown) override
    {
        auto b = button.getLocalBounds().toFloat().reduced (1.0f);
        bool active = button.getToggleState() || isDown;

        // Chrome bezel
        g.setColour (juce::Colour (0xff0f172a));
        g.fillRoundedRectangle (b, 4.0f);

        auto face = b.reduced (1.5f);
        juce::ColourGradient grad (
            active ? juce::Colour (0xff7c3aed) : (isHighlighted ? juce::Colour (0xffcbd5e1) : juce::Colour (0xffe2e8f0)),
            face.getX(), face.getY(),
            active ? juce::Colour (0xff0284c7) : juce::Colour (0xff64748b),
            face.getX(), face.getBottom(), false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (face, 3.0f);

        // Top gloss highlight
        g.setColour (juce::Colours::white.withAlpha (0.55f));
        g.drawHorizontalLine (static_cast<int> (face.getY() + 1), face.getX() + 2, face.getRight() - 2);

        // LED dot
        auto ledColour = active ? juce::Colour (0xff38bdf8) : juce::Colour (0xff334155);
        if (active)
        {
            g.setColour (ledColour.withAlpha (0.45f));
            g.fillEllipse (face.getCentreX() - 5.0f, face.getY() + 2.5f, 10.0f, 10.0f);
        }
        g.setColour (ledColour);
        g.fillEllipse (face.getCentreX() - 2.5f, face.getY() + 5.0f, 5.0f, 5.0f);
    }
};
class AnalogVUMeter : public juce::Component,
                      private juce::Timer
{
public:
    explicit AnalogVUMeter (std::atomic<float>& levelDbSource)
        : rmsDbSource (levelDbSource)
    {
        startTimerHz (60);
    }

    ~AnalogVUMeter() override { stopTimer(); }

    void paint (juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();

        // Outer chrome bezel
        juce::ColourGradient bezel (
            juce::Colour (0xfff8fafc), b.getX(), b.getY(),
            juce::Colour (0xff334155), b.getRight(), b.getBottom(), false);
        g.setGradientFill (bezel);
        g.fillRoundedRectangle (b, 5.0f);

        auto face = b.reduced (4.0f);

        // Cool neon-blue backlit VU faceplate
        juce::ColourGradient backlight (
            juce::Colour (0xffe0f2fe), face.getCentreX(), face.getY() + 4.0f,
            juce::Colour (0xff1e3a8a), face.getCentreX(), face.getBottom(), true);
        g.setGradientFill (backlight);
        g.fillRoundedRectangle (face, 3.0f);

        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (face.toNearestInt());

        const float pivotX = face.getCentreX();
        const float pivotY = face.getBottom() + face.getHeight() * 0.48f;
        const float radius = face.getHeight() * 1.18f;
        const float minAngle = juce::degreesToRadians (-42.0f);
        const float maxAngle = juce::degreesToRadians (42.0f);

        auto dbToAngle = [minAngle, maxAngle] (float db)
        {
            float norm = juce::jlimit (0.0f, 1.0f, (db + 20.0f) / 23.0f);
            return juce::jmap (norm, minAngle, maxAngle);
        };

        // Arcs
        juce::Path normalArc;
        normalArc.addCentredArc (pivotX, pivotY, radius, radius, 0.0f,
                                 dbToAngle (-20.0f), dbToAngle (0.0f), true);
        g.setColour (juce::Colour (0xff0f172a));
        g.strokePath (normalArc, juce::PathStrokeType (1.8f));

        juce::Path redArc;
        redArc.addCentredArc (pivotX, pivotY, radius, radius, 0.0f,
                              dbToAngle (0.0f), dbToAngle (3.0f), true);
        g.setColour (juce::Colour (0xffa855f7));
        g.strokePath (redArc, juce::PathStrokeType (3.2f));

        void paint (juce::Graphics& g) override
{
    auto w = static_cast<float> (getWidth());
    auto h = static_cast<float> (getHeight());

    // Liquid-chrome mirror faceplate gradient
    juce::ColourGradient chrome (
        juce::Colour (0xfff8fafc), 0.0f, 0.0f,
        juce::Colour (0xff94a3b8), 0.0f, h, false);
    chrome.addColour (0.25, juce::Colour (0xffcbd5e1));
    chrome.addColour (0.48, juce::Colour (0xffffffff));
    chrome.addColour (0.52, juce::Colour (0xff64748b));
    chrome.addColour (0.78, juce::Colour (0xffe2e8f0));
    g.setGradientFill (chrome);
    g.fillAll();

    // Subtle specular diagonal sheen
    juce::ColourGradient sheen (
        juce::Colours::white.withAlpha (0.35f), 0.0f, 0.0f,
        juce::Colours::transparentWhite, w * 0.6f, h, false);
    g.setGradientFill (sheen);
    g.fillAll();

    // Chrome rack ears & Phillips screws
    auto drawScrew = [&g] (float sx, float sy)
    {
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillEllipse (sx - 7.5f, sy - 7.5f, 15.0f, 15.0f);
        juce::ColourGradient sg (
            juce::Colour (0xffffffff), sx - 5.0f, sy - 5.0f,
            juce::Colour (0xff475569), sx + 5.0f, sy + 5.0f, false);
        g.setGradientFill (sg);
        g.fillEllipse (sx - 6.0f, sy - 6.0f, 12.0f, 12.0f);
        g.setColour (juce::Colour (0xff1e293b));
        g.drawLine (sx - 3.5f, sy - 2.0f, sx + 3.5f, sy + 2.0f, 1.5f);
        g.drawLine (sx - 2.0f, sy + 3.5f, sx + 2.0f, sy - 3.5f, 1.5f);
    };

    g.setColour (juce::Colour (0xff475569).withAlpha (0.6f));
    g.drawVerticalLine (34, 0.0f, h);
    g.drawVerticalLine (getWidth() - 34, 0.0f, h);
    drawScrew (17.0f, 26.0f);
    drawScrew (17.0f, h - 26.0f);
    drawScrew (w - 17.0f, 26.0f);
    drawScrew (w - 17.0f, h - 26.0f);

    // Top Header Plate & "ETHER AUDIO" Branding
    g.setColour (juce::Colour (0xff0f172a).withAlpha (0.92f));
    g.fillRect (35.0f, 12.0f, w - 70.0f, 54.0f);

    // Neon blue/purple accent strip under header
    juce::ColourGradient ledBar (
        juce::Colour (0xff38bdf8), 35.0f, 66.0f,
        juce::Colour (0xffa855f7), w - 35.0f, 66.0f, false);
    g.setGradientFill (ledBar);
    g.fillRect (35.0f, 65.0f, w - 70.0f, 2.5f);

    g.setColour (juce::Colour (0xfff8fafc));
    g.setFont (juce::Font (juce::FontOptions (22.0f, juce::Font::bold)));
    g.drawText ("ETHER AUDIO", 52, 18, 260, 26, juce::Justification::centredLeft);

    g.setColour (juce::Colour (0xff38bdf8));
    g.setFont (juce::Font (juce::FontOptions (10.0f, juce::Font::bold)));
    g.drawText ("MODEL EC-1  //  CHROME MIRROR EDITION", 53, 42, 300, 16, juce::Justification::centredLeft);

    // Recessed section plates
    auto drawSection = [&g] (float x, float y, float sw, float sh, const juce::String& title)
    {
        g.setColour (juce::Colour (0xff0f172a).withAlpha (0.14f));
        g.fillRoundedRectangle (x, y, sw, sh, 4.0f);
        g.setColour (juce::Colour (0xff334155).withAlpha (0.75f));
        g.drawRoundedRectangle (x, y, sw, sh, 4.0f, 1.2f);
        g.setColour (juce::Colour (0xff0f172a));
        g.setFont (juce::Font (juce::FontOptions (10.5f, juce::Font::bold)));
        g.drawText (title, static_cast<int> (x), static_cast<int> (y + 6),
                    static_cast<int> (sw), 14, juce::Justification::centred);
    };

    drawSection (48.0f,  80.0f,  w - 96.0f, 128.0f, "PRE-AMP  /  DYNAMICS  /  DE-ESSER");
    drawSection (48.0f,  220.0f, w - 96.0f, 128.0f, "EQ  /  REVERB  /  OUTPUT STAGE");
}
        // Ticks & labels
        struct Tick { float db; const char* text; };
        const Tick ticks[] = {
            { -20.0f, "-20" }, { -10.0f, "-10" }, { -7.0f, "-7" },
            { -5.0f,  "-5"  }, { -3.0f,  "-3"  }, { 0.0f,  "0"  },
            { 3.0f,   "+3"  }
        };

        g.setFont (juce::Font (juce::FontOptions (8.5f, juce::Font::bold)));
        for (auto& t : ticks)
        {
            float a = dbToAngle (t.db);
            g.setColour (t.db > 0.0f ? juce::Colour (0xff7e22ce) : juce::Colour (0xff0f172a));
            g.drawLine (pivotX + std::sin (a) * (radius - 1.0f), pivotY - std::cos (a) * (radius - 1.0f),
                        pivotX + std::sin (a) * (radius + 6.0f), pivotY - std::cos (a) * (radius + 6.0f), 1.4f);
            g.drawText (t.text, static_cast<int> (pivotX + std::sin (a) * (radius + 14.0f) - 12),
                        static_cast<int> (pivotY - std::cos (a) * (radius + 14.0f) - 5),
                        24, 10, juce::Justification::centred);
        }

        // Animated needle
        float na = dbToAngle (currentDb);
        float tx = pivotX + std::sin (na) * (radius + 5.0f);
        float ty = pivotY - std::cos (na) * (radius + 5.0f);
        g.setColour (juce::Colours::black.withAlpha (0.25f));
        g.drawLine (pivotX + 2.0f, pivotY + 1.0f, tx + 2.0f, ty + 1.0f, 2.2f);
        g.setColour (juce::Colour (0xff0f172a));
        g.drawLine (pivotX, pivotY, tx, ty, 1.8f);

        // Glass glare
        juce::ColourGradient glare (
            juce::Colours::white.withAlpha (0.35f), face.getX(), face.getY(),
            juce::Colours::transparentWhite, face.getCentreX(), face.getCentreY(), false);
        g.setGradientFill (glare);
        g.fillRect (face);
    }

private:
    void timerCallback() override
    {
        float targetDb = juce::jlimit (-24.0f, 3.0f, rmsDbSource.load());
        currentDb += (targetDb - currentDb) * ((targetDb > currentDb) ? 0.35f : 0.14f);
        repaint();
    }

    std::atomic<float>& rmsDbSource;
    float currentDb = -20.0f;
};
//==============================================================================
class LuckyEditor : public juce::AudioProcessorEditor
{
public:
    explicit LuckyEditor (LuckyProcessor& p)
        : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&laf);

        for (int i = 0; i < 11; ++i)
        {
            auto* s = knobs[i] = new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag,
                                                   juce::Slider::TextBoxBelow);
            s->setName (names[i]);
            s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 14);
            s->setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
            s->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            addAndMakeVisible (s);
            attachments[i] = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
                proc.apvts, ids[i], *s);

            auto* l = labels[i] = new juce::Label ({}, names[i]);
            l->setJustificationType (juce::Justification::centred);
            l->setColour (juce::Label::textColourId, juce::Colour (0xfffef3c7));
            l->setFont (juce::Font (10.0f, juce::Font::bold));
            addAndMakeVisible (l);
        }

        // delay mix as 12th knob area - index 12 in params, use separate
        delayMix.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        delayMix.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 64, 14);
        delayMix.setColour (juce::Slider::textBoxTextColourId, juce::Colours::white);
        delayMix.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible (delayMix);
        delayMixAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
            proc.apvts, "DELAY_MIX", delayMix);
        delayMixLabel.setText ("Delay Mix", juce::dontSendNotification);
        delayMixLabel.setJustificationType (juce::Justification::centred);
        delayMixLabel.setColour (juce::Label::textColourId, juce::Colour (0xfffef3c7));
        delayMixLabel.setFont (juce::Font (10.0f, juce::Font::bold));
        addAndMakeVisible (delayMixLabel);

        delayBox.addItemList ({ "1/4", "1/8D", "1/8", "1/8T", "1/16" }, 1);
        delayBox.setSelectedItemIndex (1, juce::dontSendNotification);
        addAndMakeVisible (delayBox);
        delayBox.onChange = [this]
        {
            if (auto* param = proc.apvts.getParameter ("DELAY_DIV"))
            {
                const float v = (float) delayBox.getSelectedItemIndex();
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 (v));
                param->endChangeGesture();
            }
        };

        for (int i = 0; i < 4; ++i)
        {
            auto* b = presetBtns[i] = new juce::TextButton (presetNames[i]);
            b->setClickingTogglesState (true);
            b->setRadioGroupId (1);
            addAndMakeVisible (b);
            b->onClick = [this, i]
            {
                proc.applyPreset (i);
            };
        }
        presetBtns[0]->setToggleState (true, juce::dontSendNotification);

        title.setText ("LUCKY", juce::dontSendNotification);
        title.setJustificationType (juce::Justification::centred);
        title.setColour (juce::Label::textColourId, juce::Colour (0xfffbbf24));
        title.setFont (juce::Font (32.0f, juce::Font::bold));
        addAndMakeVisible (title);

        subtitle.setText ("VOCAL CHAIN  ·  LUCKY PRESETS", juce::dontSendNotification);
        subtitle.setJustificationType (juce::Justification::centred);
        subtitle.setColour (juce::Label::textColourId, juce::Colour (0xfffde047));
        subtitle.setFont (juce::Font (12.0f, juce::Font::bold));
        addAndMakeVisible (subtitle);

        setSize (520, 480);
    }

    ~LuckyEditor() override
    {
        setLookAndFeel (nullptr);
        for (auto* s : knobs) delete s;
        for (auto* l : labels) delete l;
        for (auto* b : presetBtns) delete b;
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff0b0f17));
        auto r = getLocalBounds().toFloat().reduced (8.0f);
        juce::ColourGradient bg (juce::Colour (0xff0284c7), r.getCentreX(), r.getY(),
                                 juce::Colour (0xff0c1738), r.getCentreX(), r.getBottom(), false);
        g.setGradientFill (bg);
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (juce::Colour (0xffeab308));
        g.drawRoundedRectangle (r, 8.0f, 2.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (16);
        title.setBounds (r.removeFromTop (36));
        subtitle.setBounds (r.removeFromTop (20));
        r.removeFromTop (8);

        auto presetRow = r.removeFromTop (36);
        auto delayArea = presetRow.removeFromLeft (90);
        delayBox.setBounds (delayArea.reduced (2));
        for (int i = 0; i < 4; ++i)
            presetBtns[i]->setBounds (presetRow.removeFromLeft (presetRow.getWidth() / (4 - i)).reduced (3, 2));

        r.removeFromTop (10);

        // 2 rows of 5 knobs + output + delay mix
        const int cols = 5;
        auto grid = r.removeFromTop (280);
        int cellW = grid.getWidth() / cols;
        int cellH = grid.getHeight() / 2;

        for (int i = 0; i < 10; ++i)
        {
            int row = i / cols, col = i % cols;
            auto cell = juce::Rectangle<int> (grid.getX() + col * cellW, grid.getY() + row * cellH, cellW, cellH);
            labels[i]->setBounds (cell.removeFromBottom (16));
            knobs[i]->setBounds (cell.reduced (4));
        }

        auto bottom = r;
        int half = bottom.getWidth() / 2;
        auto left = bottom.removeFromLeft (half);
        labels[10]->setBounds (left.removeFromBottom (16)); // Output
        knobs[10]->setBounds (left.reduced (8));
        delayMixLabel.setBounds (bottom.removeFromBottom (16));
        delayMix.setBounds (bottom.reduced (8));
    }

private:
    LuckyProcessor& proc;
    LuckyLookAndFeel laf;

    juce::Label title, subtitle;
    juce::Slider* knobs[11] {};
    juce::Label* labels[11] {};
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachments[11];

    juce::Slider delayMix;
    juce::Label delayMixLabel;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> delayMixAtt;

    juce::ComboBox delayBox;
    juce::TextButton* presetBtns[4] {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LuckyEditor)
};

juce::AudioProcessorEditor* LuckyProcessor::createEditor()
{
    return new LuckyEditor (*this);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new LuckyProcessor();
}
