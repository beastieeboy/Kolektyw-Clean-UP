#include "PluginEditor.h"

// ---------- wskaźnik VU (skala -20..+3) ----------
void VuMeter::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colour (0xff0d0e10));
    g.fillRoundedRectangle (r, 8.f);
    auto face = r.reduced (8.f);
    juce::ColourGradient grad (theme::meterBg, face.getCentreX(), face.getY(),
                               theme::meterBg.darker (0.25f), face.getCentreX(), face.getBottom(), false);
    g.setGradientFill (grad);
    g.fillRoundedRectangle (face, 5.f);

    const juce::Point<float> pivot (face.getCentreX(), face.getBottom() + face.getHeight() * 0.55f);
    const float len = face.getHeight() * 1.18f;
    auto vuToAng = [] (float v) {
        v = juce::jlimit (-21.f, 3.5f, v);
        // nieliniowa skala VU: kąt ~ poziom liniowy
        const float lin = std::pow (10.f, v / 20.f);
        const float t = (lin - std::pow (10.f, -20.f / 20.f)) / (std::pow (10.f, 3.f / 20.f) - std::pow (10.f, -20.f / 20.f));
        return juce::jmap (t, -0.62f, 0.62f);
    };
    const float marks[] = { -20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3 };
    const float lblR = len * 1.0f;
    g.setFont (juce::FontOptions (10.5f));
    for (float m : marks)
    {
        const float a = vuToAng (m);
        const auto p1 = pivot.getPointOnCircumference (len * 0.86f, a);
        const auto p2 = pivot.getPointOnCircumference (len * 0.93f, a);
        g.setColour (m > 0 ? theme::needle : juce::Colour (0xff222222));
        g.drawLine ({ p1, p2 }, m == 0 ? 2.f : 1.2f);
        const auto pt = pivot.getPointOnCircumference (lblR, a);
        juce::String t = m > 0 ? "+" + juce::String ((int) m) : juce::String ((int) m);
        g.drawText (t, juce::Rectangle<float> (28.f, 12.f).withCentre (pt), juce::Justification::centred);
    }
    juce::Path red;
    red.addCentredArc (pivot.x, pivot.y, len * 0.89f, len * 0.89f, 0.f, vuToAng (0.f), vuToAng (3.f), true);
    g.setColour (theme::needle.withAlpha (0.8f));
    g.strokePath (red, juce::PathStrokeType (4.f));

    g.setColour (juce::Colour (0xff333333));
    g.setFont (juce::FontOptions (13.f, juce::Font::bold));
    g.drawText (gr ? "GAIN REDUCTION" : "OUTPUT", face.withTrimmedTop (face.getHeight() * 0.70f).toNearestInt(),
                juce::Justification::centredTop);

    g.saveState();
    g.reduceClipRegion (face.toNearestInt());
    const auto tip = pivot.getPointOnCircumference (len * 0.95f, vuToAng (value));
    g.setColour (juce::Colour (0xff111111));
    g.drawLine ({ pivot, tip }, 1.8f);
    g.restoreState();
}

// ---------- edytor ----------
FetEditor::FetEditor (FetProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&look);
    setupKnob (input, pid::input, "INPUT", true);
    setupKnob (output, pid::output, "OUTPUT", true);
    setupKnob (attack, pid::attack, "ATTACK", false);
    setupKnob (release, pid::release, "RELEASE", false);
    setupKnob (mix, pid::mix, "MIX", false);
    setupChoice (ratioBtns, pid::ratio, { "4", "8", "12", "20", "ALL" }, 1001);
    setupChoice (meterBtns, pid::meter, { "GR", "OUT" }, 1002);
    for (auto* b : { &hpfBtn, &linkBtn }) { b->setClickingTogglesState (true); addAndMakeVisible (*b); }
    hpfA = std::make_unique<BA> (proc.apvts, pid::schpf, hpfBtn);
    linkA = std::make_unique<BA> (proc.apvts, pid::link, linkBtn);
    addAndMakeVisible (vu);
    setSize (860, 340);
    startTimerHz (50);
}

FetEditor::~FetEditor() { setLookAndFeel (nullptr); }

void FetEditor::setupKnob (Knob& k, const char* id, const juce::String& name, bool big)
{
    k.s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    k.s.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    k.s.setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    k.s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    k.s.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    k.l.setText (name, juce::dontSendNotification);
    k.l.setJustificationType (juce::Justification::centred);
    k.l.setFont (juce::FontOptions (big ? 14.f : 12.f, juce::Font::bold));
    k.l.setColour (juce::Label::textColourId, big ? theme::text : theme::dim);
    addAndMakeVisible (k.s); addAndMakeVisible (k.l);
    k.a = std::make_unique<SA> (proc.apvts, id, k.s);
}

void FetEditor::setupChoice (juce::OwnedArray<juce::TextButton>& arr, const char* id, const juce::StringArray& names, int group)
{
    auto* param = proc.apvts.getParameter (id);
    for (int i = 0; i < names.size(); ++i)
    {
        auto* b = arr.add (new juce::TextButton (names[i]));
        b->setClickingTogglesState (true);
        b->setRadioGroupId (group);
        b->onClick = [param, i, b, n = names.size()] {
            if (b->getToggleState()) param->setValueNotifyingHost (param->convertTo0to1 ((float) i));
            juce::ignoreUnused (n);
        };
        addAndMakeVisible (b);
    }
}

void FetEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    auto r = getLocalBounds().toFloat().reduced (10.f);
    g.setColour (theme::panel);
    g.fillRoundedRectangle (r, 10.f);
    g.setColour (theme::edge);
    g.drawRoundedRectangle (r, 10.f, 1.f);

    g.setColour (theme::text);
    g.setFont (juce::FontOptions (20.f, juce::Font::bold));
    g.drawText ("KOLEKTYW", 28, 18, 200, 24, juce::Justification::left);
    g.setColour (theme::accent);
    g.drawText ("FET", 140, 18, 80, 24, juce::Justification::left);
    g.setColour (theme::dim);
    g.setFont (juce::FontOptions (11.f));
    g.drawText ("LIMITING AMPLIFIER  v" JucePlugin_VersionString, 28, 40, 300, 16, juce::Justification::left);
    g.drawText ("RATIO", 462, 30, 60, 14, juce::Justification::centred);
}

void FetEditor::resized()
{
    input.s.setBounds (24, 80, 130, 150);   input.l.setBounds (24, 232, 130, 18);
    output.s.setBounds (164, 80, 130, 150); output.l.setBounds (164, 232, 130, 18);
    attack.s.setBounds (310, 70, 90, 100);  attack.l.setBounds (310, 172, 90, 16);
    release.s.setBounds (310, 196, 90, 100); release.l.setBounds (310, 298, 90, 16);
    mix.s.setBounds (400, 196, 80, 100);    mix.l.setBounds (400, 298, 80, 16);
    for (int i = 0; i < ratioBtns.size(); ++i) ratioBtns[i]->setBounds (466, 48 + i * 28, 52, 24);
    vu.setBounds (540, 34, 296, 210);
    for (int i = 0; i < meterBtns.size(); ++i) meterBtns[i]->setBounds (540 + i * 60, 260, 54, 26);
    hpfBtn.setBounds (24, 280, 100, 26);
    linkBtn.setBounds (134, 280, 100, 26);
}

void FetEditor::timerCallback()
{
    const int r = (int) proc.apvts.getRawParameterValue (pid::ratio)->load();
    for (int i = 0; i < ratioBtns.size(); ++i) ratioBtns[i]->setToggleState (i == r, juce::dontSendNotification);
    const int m = (int) proc.apvts.getRawParameterValue (pid::meter)->load();
    for (int i = 0; i < meterBtns.size(); ++i) meterBtns[i]->setToggleState (i == m, juce::dontSendNotification);

    // balistyka VU ~300 ms
    const bool grMode = m == 0;
    const float target = grMode ? -proc.grDb.load() : proc.outDb.load() + 18.f; // 0 VU = -18 dBFS
    vuState += (target - vuState) * 0.15f;
    vu.setValue (vuState, grMode);
}
