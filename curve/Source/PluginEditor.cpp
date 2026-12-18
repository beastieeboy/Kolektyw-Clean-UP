#include "PluginEditor.h"

using namespace kcv;

namespace
{
    constexpr int kTop = 46, kPanel = 118, kW = 1040, kH = 620;
}

CurveEditor::CurveEditor (CurveProcessor& p) : AudioProcessorEditor (p), proc (p), curve (p)
{
    setLookAndFeel (&lnf);
    addAndMakeVisible (curve);

    analyzerBox.addItemList ({ "Analyzer: Off", "Analyzer: Pre", "Analyzer: Post", "Analyzer: Pre + Post" }, 1);
    analyzerBox.setSelectedItemIndex ((int) proc.uiState.getProperty ("analyzer", 3), juce::dontSendNotification);
    analyzerBox.onChange = [this] { proc.uiState.setProperty ("analyzer", analyzerBox.getSelectedItemIndex(), nullptr); };
    addAndMakeVisible (analyzerBox);

    static const int ranges[] = { 3, 6, 12, 30 };
    rangeBox.addItemList ({ "Range: 3 dB", "Range: 6 dB", "Range: 12 dB", "Range: 30 dB" }, 1);
    const int r = (int) proc.uiState.getProperty ("range", 12);
    rangeBox.setSelectedItemIndex (r <= 3 ? 0 : r <= 6 ? 1 : r <= 12 ? 2 : 3, juce::dontSendNotification);
    rangeBox.onChange = [this] { proc.uiState.setProperty ("range", ranges[juce::jlimit (0, 3, rangeBox.getSelectedItemIndex())], nullptr); curve.repaint(); };
    addAndMakeVisible (rangeBox);

    setupKnob (outKnob, outLabel, "OUTPUT");
    setupKnob (scaleKnob, scaleLabel, "SCALE");
    outKnob.setSliderStyle (juce::Slider::LinearBar);
    scaleKnob.setSliderStyle (juce::Slider::LinearBar);
    outKnob.setColour (juce::Slider::trackColourId, theme::panelHi.brighter (0.15f));
    scaleKnob.setColour (juce::Slider::trackColourId, theme::panelHi.brighter (0.15f));
    outKnob.setTooltip ("Output gain");
    scaleKnob.setTooltip ("Gain scale: multiplies the gain of every band (100 % = as drawn)");
    outAtt = std::make_unique<SA> (proc.apvts, id::outGain, outKnob);
    scaleAtt = std::make_unique<SA> (proc.apvts, id::gainScale, scaleKnob);
    outKnob.setDoubleClickReturnValue (true, 0.0);
    scaleKnob.setDoubleClickReturnValue (true, 100.0);

    bypassBtn.setClickingTogglesState (true);
    bypassBtn.setColour (juce::TextButton::buttonOnColourId, theme::danger);
    addAndMakeVisible (bypassBtn);
    bypassAtt = std::make_unique<BA> (proc.apvts, id::bypass, bypassBtn);

    // band panel
    bandTitle.setFont (juce::FontOptions (18.f, juce::Font::bold));
    addAndMakeVisible (bandTitle);
    hint.setText ("Double-click the graph to add a band.  Drag a point to move it (Shift = fine, Cmd = gain only).  "
                  "Wheel = Q.  Double-click a point = bypass.  Alt-click = delete.  Right-click = menu.",
                  juce::dontSendNotification);
    hint.setColour (juce::Label::textColourId, theme::textDim);
    hint.setJustificationType (juce::Justification::centred);
    addChildComponent (hint);

    onBtn.setClickingTogglesState (true);
    for (auto* b : { &onBtn, &listenBtn, &deleteBtn }) addAndMakeVisible (*b);
    listenBtn.setTooltip ("Hold to hear only what this band touches");
    listenBtn.onStateChange = [this] { proc.listenBand = listenBtn.isDown() ? curve.getSelected() : -1; };
    deleteBtn.onClick = [this] { curve.deleteBand (curve.getSelected()); };

    typeBox.addItemList (typeNames(), 1);
    slopeBox.addItemList (slopeNames(), 1);
    placeBox.addItemList (placementNames(), 1);
    auto lab = [this] (juce::Label& l, const juce::String& t)
    {
        l.setText (t, juce::dontSendNotification);
        l.setFont (juce::FontOptions (11.f));
        l.setColour (juce::Label::textColourId, theme::textDim);
        addAndMakeVisible (l);
    };
    lab (typeLabel, "TYPE"); lab (slopeLabel, "SLOPE"); lab (placeLabel, "STEREO");
    for (auto* c : { &typeBox, &slopeBox, &placeBox }) addAndMakeVisible (*c);

    setupKnob (freqKnob, freqLabel, "FREQ");
    setupKnob (gainKnob, gainLabel, "GAIN");
    setupKnob (qKnob, qLabel, "Q");

    curve.onSelect = [this] (int b) { bindBand (b); };
    bindBand (-1);

    setResizable (true, true);
    setResizeLimits (820, 500, 2000, 1300);
    setSize (kW, kH);
    startTimerHz (10);
}

CurveEditor::~CurveEditor()
{
    proc.listenBand = -1;
    setLookAndFeel (nullptr);
}

void CurveEditor::setupKnob (juce::Slider& s, juce::Label& l, const juce::String& name)
{
    s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
    s.setColour (juce::Slider::rotarySliderFillColourId, theme::accent);
    addAndMakeVisible (s);
    l.setText (name, juce::dontSendNotification);
    l.setFont (juce::FontOptions (11.f));
    l.setJustificationType (juce::Justification::centred);
    l.setColour (juce::Label::textColourId, theme::textDim);
    addAndMakeVisible (l);
}

void CurveEditor::bindBand (int b)
{
    if (b == bound) { updateBandEnablement(); return; }
    bound = b;
    freqAtt.reset(); gainAtt.reset(); qAtt.reset(); typeAtt.reset(); slopeAtt.reset(); placeAtt.reset(); onAtt.reset();
    proc.listenBand = -1;

    const bool has = b >= 0;
    for (juce::Component* c : std::initializer_list<juce::Component*> { &bandTitle, &onBtn, &listenBtn, &deleteBtn, &typeBox, &slopeBox, &placeBox,
                                                                       &freqKnob, &gainKnob, &qKnob, &freqLabel, &gainLabel, &qLabel,
                                                                       &typeLabel, &slopeLabel, &placeLabel })
        c->setVisible (has);
    hint.setVisible (! has);
    if (! has) return;

    const auto col = theme::band (b);
    bandTitle.setText ("BAND " + juce::String (b + 1), juce::dontSendNotification);
    bandTitle.setColour (juce::Label::textColourId, col);
    for (auto* k : { &freqKnob, &gainKnob, &qKnob }) k->setColour (juce::Slider::rotarySliderFillColourId, col);
    onBtn.setColour (juce::TextButton::buttonOnColourId, col);

    freqAtt  = std::make_unique<SA> (proc.apvts, bid (b, "freq"), freqKnob);
    gainAtt  = std::make_unique<SA> (proc.apvts, bid (b, "gain"), gainKnob);
    qAtt     = std::make_unique<SA> (proc.apvts, bid (b, "q"), qKnob);
    typeAtt  = std::make_unique<CA> (proc.apvts, bid (b, "type"), typeBox);
    slopeAtt = std::make_unique<CA> (proc.apvts, bid (b, "slope"), slopeBox);
    placeAtt = std::make_unique<CA> (proc.apvts, bid (b, "place"), placeBox);
    onAtt    = std::make_unique<BA> (proc.apvts, bid (b, "on"), onBtn);
    gainKnob.setDoubleClickReturnValue (true, 0.0);
    qKnob.setDoubleClickReturnValue (true, 1.0);
    updateBandEnablement();
    resized();
}

void CurveEditor::updateBandEnablement()
{
    if (bound < 0) return;
    const auto t = proc.targetSpec (bound).type;
    gainKnob.setEnabled (typeHasGain (t));
    gainKnob.setAlpha (typeHasGain (t) ? 1.f : 0.35f);
    slopeBox.setEnabled (typeHasSlope (t));
    slopeBox.setAlpha (typeHasSlope (t) ? 1.f : 0.35f);
}

void CurveEditor::timerCallback()
{
    const int sel = curve.getSelected();
    if (sel >= 0 && ! proc.bandUsed (sel)) curve.setSelected (-1);
    else updateBandEnablement();
}

void CurveEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    auto top = getLocalBounds().removeFromTop (kTop);
    g.setColour (theme::text);
    g.setFont (juce::FontOptions (19.f, juce::Font::bold));
    g.drawText ("KOLEKTYW", top.withTrimmedLeft (16).withWidth (120), juce::Justification::centredLeft);
    g.setColour (theme::accent);
    g.drawText ("CURVE", top.withTrimmedLeft (116).withWidth (90), juce::Justification::centredLeft);
    g.setColour (theme::textDim);
    g.setFont (juce::FontOptions (11.f));
    g.drawText ("v" JucePlugin_VersionString, top.withTrimmedLeft (186).withWidth (60), juce::Justification::centredLeft);

    auto panel = getLocalBounds().removeFromBottom (kPanel).reduced (10, 8).toFloat();
    g.setColour (theme::panel);
    g.fillRoundedRectangle (panel, 8.f);
    if (bound >= 0)
    {
        g.setColour (theme::band (bound).withAlpha (0.6f));
        g.fillRoundedRectangle (panel.withWidth (4.f), 2.f);
    }
}

void CurveEditor::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (kTop).reduced (10, 9);
    bypassBtn.setBounds (top.removeFromRight (84));
    top.removeFromRight (10);
    outKnob.setBounds (top.removeFromRight (120));
    outLabel.setBounds (top.removeFromRight (52));
    top.removeFromRight (6);
    scaleKnob.setBounds (top.removeFromRight (100));
    scaleLabel.setBounds (top.removeFromRight (46));
    top.removeFromRight (14);
    rangeBox.setBounds (top.removeFromRight (130));
    top.removeFromRight (8);
    analyzerBox.setBounds (top.removeFromRight (170));

    auto panel = r.removeFromBottom (kPanel).reduced (10, 8);
    curve.setBounds (r.reduced (10, 0));

    hint.setBounds (panel);
    auto p = panel.reduced (16, 8);
    auto left = p.removeFromLeft (110);
    bandTitle.setBounds (left.removeFromTop (30));
    left.removeFromTop (6);
    onBtn.setBounds (left.removeFromTop (26).withWidth (50));
    deleteBtn.setBounds (onBtn.getBounds().translated (0, 32).withWidth (70));

    auto combos = p.removeFromLeft (200);
    auto row = [&] (juce::Label& l, juce::ComboBox& c)
    {
        auto line = combos.removeFromTop (28);
        l.setBounds (line.removeFromLeft (56));
        c.setBounds (line.reduced (0, 2));
        combos.removeFromTop (4);
    };
    row (typeLabel, typeBox); row (slopeLabel, slopeBox); row (placeLabel, placeBox);

    p.removeFromLeft (24);
    for (auto [k, l] : { std::pair<juce::Slider*, juce::Label*> { &freqKnob, &freqLabel }, { &gainKnob, &gainLabel }, { &qKnob, &qLabel } })
    {
        auto c = p.removeFromLeft (96);
        l->setBounds (c.removeFromTop (14));
        k->setBounds (c);
        p.removeFromLeft (8);
    }
    listenBtn.setBounds (p.removeFromRight (90).withSizeKeepingCentre (90, 30));
}
