#include "PluginEditor.h"

using namespace kc;

KcLookAndFeel::KcLookAndFeel()
{
    setColour (juce::Slider::textBoxTextColourId, theme::text);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
}

void KcLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                      float a0, float a1, juce::Slider&)
{
    const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (8.0f);
    const float radius = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
    const auto c = r.getCentre();
    const float ang = a0 + pos * (a1 - a0);
    const float track = radius * 0.13f;

    juce::Path bgArc, valArc;
    bgArc.addCentredArc (c.x, c.y, radius - track, radius - track, 0.0f, a0, a1, true);
    valArc.addCentredArc (c.x, c.y, radius - track, radius - track, 0.0f, a0, ang, true);
    g.setColour (theme::panelHi);
    g.strokePath (bgArc, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setGradientFill (juce::ColourGradient (theme::accent.darker (0.4f), c.x - radius, c.y + radius,
                                             theme::accent, c.x + radius, c.y - radius, false));
    g.strokePath (valArc, juce::PathStrokeType (track, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float knobR = radius - track * 2.4f;
    g.setGradientFill (juce::ColourGradient (theme::panelHi.brighter (0.15f), c.x, c.y - knobR,
                                             theme::panel.darker (0.3f), c.x, c.y + knobR, false));
    g.fillEllipse (c.x - knobR, c.y - knobR, knobR * 2, knobR * 2);
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.drawEllipse (c.x - knobR, c.y - knobR, knobR * 2, knobR * 2, 1.5f);

    juce::Path tick;
    tick.addRoundedRectangle (-2.0f, -knobR + 6.0f, 4.0f, knobR * 0.42f, 2.0f);
    g.setColour (theme::text);
    g.fillPath (tick, juce::AffineTransform::rotation (ang).translated (c.x, c.y));
}

void KcLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool hl, bool)
{
    auto r = b.getLocalBounds().toFloat().reduced (1.0f);
    const bool on = b.getToggleState();
    const auto col = b.getButtonText() == "BYPASS" ? theme::danger : theme::accent;
    g.setColour (on ? col.withAlpha (0.22f) : theme::panelHi.withAlpha (hl ? 1.0f : 0.8f));
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (on ? col : theme::textDim.withAlpha (0.5f));
    g.drawRoundedRectangle (r, 6.0f, 1.2f);
    g.setColour (on ? col : theme::textDim);
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    g.drawText (b.getButtonText(), r, juce::Justification::centred);
}

void ReductionDisplay::tick()
{
    for (int i = 0; i < CleanEngine::numBands; ++i)
    {
        const float target = engine.meterBandDb[(size_t) i].load (std::memory_order_relaxed);
        auto& s = shown[(size_t) i];
        s += (target < s ? 0.6f : 0.25f) * (target - s);
    }
    repaint();
}

void ReductionDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (theme::panel);
    g.fillRoundedRectangle (r, 8.0f);

    auto plot = r.reduced (14.0f, 14.0f).withTrimmedBottom (14.0f).withTrimmedLeft (34.0f);
    const float maxDb = 40.0f;

    g.setFont (juce::FontOptions (10.0f));
    for (int db = 0; db <= 40; db += 10)
    {
        const float yy = plot.getY() + plot.getHeight() * db / maxDb;
        g.setColour (theme::panelHi);
        g.drawHorizontalLine ((int) yy, plot.getX(), plot.getRight());
        g.setColour (theme::textDim);
        g.drawText (db == 0 ? juce::String ("0 dB") : "-" + juce::String (db), juce::Rectangle<float> (r.getX() + 2, yy - 6, 30, 12),
                    juce::Justification::centredRight);
    }

    const int n = CleanEngine::numBands;
    const float bw = plot.getWidth() / n;
    for (int i = 0; i < n; ++i)
    {
        const float red = juce::jlimit (0.0f, maxDb, -shown[(size_t) i]);
        const float hgt = plot.getHeight() * red / maxDb;
        auto bar = juce::Rectangle<float> (plot.getX() + i * bw + 1.5f, plot.getY(), bw - 3.0f, hgt);
        g.setGradientFill (juce::ColourGradient (theme::accent, 0, plot.getY(),
                                                 theme::accent2, 0, plot.getBottom(), false));
        g.fillRoundedRectangle (bar, 2.0f);
    }

    g.setColour (theme::textDim);
    const char* labels[] = { "0", "500", "1k", "4k", "20k" };
    const int idx[] = { 0, 5, 10, 20, 30 };
    for (int k = 0; k < 5; ++k)
        g.drawText (labels[k], juce::Rectangle<float> (plot.getX() + idx[k] * bw - 10, plot.getBottom() + 2, bw + 20, 12),
                    juce::Justification::centred);
}

KolektywCleanEditor::KolektywCleanEditor (KolektywCleanProcessor& p)
    : AudioProcessorEditor (&p), proc (p), display (p.engine),
      amountAtt (p.apvts, params::amount, amount),
      bypassAtt (p.apvts, params::bypass, bypass),
      fftAtt (p.apvts, params::fft, fftBtn),
      releaseAtt (p.apvts, params::release, releaseSl),
      outAtt (p.apvts, params::output, outSl),
      brutalAtt (p.apvts, params::brutal, brutalBtn),
      lowAtt (p.apvts, params::lowkeep, lowBtn),
      topAtt (p.apvts, params::toptame, topBtn)
{
    setLookAndFeel (&lnf);
    amount.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    amount.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 90, 22);
    amount.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    amount.setDoubleClickReturnValue (true, 50.0);
    amount.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    amount.setColour (juce::Slider::textBoxTextColourId, theme::text);
    addAndMakeVisible (amount);
    addAndMakeVisible (bypass);
    fftBtn.setTooltip ("FFT: fine 50 Hz mask over the whole band (cuts music between voice harmonics). Off = 32 bands as in 2.7.");
    releaseSl.setSliderStyle (juce::Slider::LinearHorizontal);
    releaseSl.setTextBoxStyle (juce::Slider::TextBoxRight, false, 90, 20);
    releaseSl.setDoubleClickReturnValue (true, 30.0);
    releaseSl.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    releaseSl.setColour (juce::Slider::textBoxTextColourId, theme::text);
    releaseSl.setColour (juce::Slider::trackColourId, theme::accent);
    releaseSl.setTooltip ("Release: 0 = fast (10 ms, no hold), 100 = soft (slow return, hold, smoothing) - less pumping");
    addAndMakeVisible (releaseSl);
    outSl.setSliderStyle (juce::Slider::LinearHorizontal);
    outSl.setTextBoxStyle (juce::Slider::TextBoxRight, false, 64, 20);
    outSl.setDoubleClickReturnValue (true, 0.0);
    outSl.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    outSl.setColour (juce::Slider::textBoxTextColourId, theme::text);
    outSl.setColour (juce::Slider::trackColourId, theme::accent);
    outSl.setTooltip ("OUTPUT: level after the plugin (+-12 dB). Use it to match levels when comparing with DeFeedback.");
    addAndMakeVisible (outSl);
    brutalBtn.setTooltip ("BRUTAL: knob goes to -40 dB and doubtful bins are cut harder (more bleed removed, some voice loss)");
    addAndMakeVisible (brutalBtn);
    lowBtn.setTooltip ("LOW 120: no cut below 120 Hz (fade-in to 200 Hz). Off = full band like DeFeedback.");
    addAndMakeVisible (lowBtn);
    topBtn.setTooltip ("TOP CALM: 7-12 kHz follows the voice and is smoothed in time (less cymbal rustle). Off = 2.15.1.");
    addAndMakeVisible (topBtn);
    lookBox.addItemList ({ "0 ms", "1 ms", "2 ms", "3 ms" }, 1);
    lookBox.setTooltip ("LOOKAHEAD: delays the audio 0-3 ms so the cut lands earlier on snare hits and word starts (adds that much latency)");
    addAndMakeVisible (lookBox);
    lookAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, params::look, lookBox);
    lookLbl.setText ("LOOKAHEAD", juce::dontSendNotification);
    lookLbl.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (lookLbl);
    styleBox.addItemList ({ "Klasyczny", "Gladki", "Spokojny" }, 1);
    styleBox.setTooltip ("STYLE: Gladki = smooth mask (blind-test winner 14.12), Spokojny = calmest background, Klasyczny = 2.12 gate path");
    addAndMakeVisible (styleBox);
    styleAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (p.apvts, params::style, styleBox);
    addAndMakeVisible (fftBtn);
    addAndMakeVisible (display);
    setSize (560, 370);
    startTimerHz (30);
}

KolektywCleanEditor::~KolektywCleanEditor() { setLookAndFeel (nullptr); }

void KolektywCleanEditor::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    auto r = getLocalBounds().reduced (18);
    auto top = r.removeFromTop (34);
    // logo: glows while the plugin is processing (not bypassed, amount > 0)
    {
        auto logo = top.removeFromLeft (230);
        const juce::String name ("KOLEKTYW CLEAN");
        const auto font = juce::FontOptions (21.0f, juce::Font::bold);
        if (glow > 0.01f)
        {
            juce::Image img (juce::Image::ARGB, logo.getWidth() + 40, logo.getHeight() + 40, true);
            {
                juce::Graphics gi (img);
                gi.setColour (theme::accent);
                gi.setFont (font);
                gi.drawText (name, juce::Rectangle<int> (20, 20, logo.getWidth(), logo.getHeight()), juce::Justification::centredLeft);
            }
            juce::GlowEffect ge;
            ge.setGlowProperties (6.0f + 4.0f * glow, theme::accent.withAlpha (0.55f * glow));
            juce::Image glowImg (juce::Image::ARGB, img.getWidth(), img.getHeight(), true);
            {
                juce::Graphics gg (glowImg);
                ge.applyEffect (img, gg, 1.0f, 1.0f);
            }
            g.setOpacity (glow);
            g.drawImageAt (glowImg, logo.getX() - 20, logo.getY() - 20);
            g.setOpacity (1.0f);
        }
        g.setColour (theme::text.interpolatedWith (theme::accent.brighter (0.6f), 0.5f * glow));
        g.setFont (font);
        g.drawText (name, logo, juce::Justification::centredLeft);
    }
    g.setFont (juce::FontOptions (11.0f));
    g.setColour (theme::textDim);
    g.drawText ("v" JucePlugin_VersionString, top.removeFromLeft (60), juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (12.0f));
    g.setColour (theme::accent);
    g.drawText ("LATENCY " + juce::String (proc.getLatencySamples()) + " smp", top, juce::Justification::centredRight);
    {   // 2.15: side-chain 3/4 status
        const bool on = proc.engine.meterRefActive.load (std::memory_order_relaxed);
        g.setColour (on ? theme::accent : theme::textDim);
        g.drawText (proc.engine.modelHasRef() ? (on ? "3/4 ON" : "3/4 --") : "", top.withTrimmedRight (130), juce::Justification::centredRight);
    }
    if (proc.engine.meterModelOk.load (std::memory_order_relaxed) == 0)
    {   // 2.18: never pretend to clean when the network is gone
        g.setColour (juce::Colours::red);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        g.drawText ("MODEL ERROR - PASS-THROUGH", top.withTrimmedRight (200), juce::Justification::centredRight);
    }

    // left column labels
    g.setColour (theme::textDim);
    g.setFont (juce::FontOptions (12.0f, juce::Font::bold));
    g.drawText ("CLEAN AMOUNT", juce::Rectangle<int> (18, 62, 190, 16), juce::Justification::centred);
    g.drawText ("RELEASE", juce::Rectangle<int> (18, 330, 80, 20), juce::Justification::centredLeft);
    g.drawText ("OUTPUT", juce::Rectangle<int> (getWidth() - 296, 330, 60, 20), juce::Justification::centredLeft);
    g.setFont (juce::FontOptions (10.0f));
    g.drawText ("szybko", juce::Rectangle<int> (96, 346, 60, 12), juce::Justification::centredLeft);
    g.drawText ("miekko", juce::Rectangle<int> (getWidth() - 200, 346, 80, 12), juce::Justification::centredRight);

    // status line under display
    auto status = juce::Rectangle<int> (226, 268, getWidth() - 244, 18);
    g.setFont (juce::FontOptions (12.0f));
    g.setColour (theme::text);
    g.drawText ("REDUKCJA " + juce::String (avgShown, 1) + " dB", status.removeFromLeft (130), juce::Justification::centredLeft);
    const bool voice = vadShown > 0.5f;
    g.setColour (voice ? theme::accent : theme::panelHi);
    g.fillEllipse ((float) status.getX(), (float) status.getCentreY() - 5.0f, 10.0f, 10.0f);
    g.setColour (theme::textDim);
    g.drawText ("GLOS", status.withTrimmedLeft (16).removeFromLeft (60), juce::Justification::centredLeft);
    g.drawText ("CPU " + juce::String (cpuShown * 100.0f, 1) + " %", status, juce::Justification::centredRight);
}

void KolektywCleanEditor::resized()
{
    amount.setBounds (18, 80, 190, 190);
    bypass.setBounds (18, 284, 60, 28);
    fftBtn.setBounds (83, 284, 60, 28);
    brutalBtn.setBounds (148, 284, 60, 28);
    lookLbl.setBounds (214, 284, 84, 28);
    lookBox.setBounds (298, 284, 66, 28);
    styleBox.setBounds (370, 284, 104, 28);
    lowBtn.setBounds (480, 284, 72, 28);
    releaseSl.setBounds (96, 328, getWidth() - 400, 22);
    outSl.setBounds (getWidth() - 236, 328, 136, 22);
    topBtn.setBounds (getWidth() - 96, 322, 88, 28);
    display.setBounds (226, 62, getWidth() - 244, 200);
}

void KolektywCleanEditor::timerCallback()
{
    display.tick();
    avgShown += 0.3f * (proc.engine.meterAvgDb.load() - avgShown);
    vadShown += 0.3f * (proc.engine.meterVad.load() - vadShown);
    cpuShown += 0.1f * (proc.cpuLoad.load() - cpuShown);

    const bool bypassed = proc.apvts.getRawParameterValue (params::bypass)->load() > 0.5f;
    const bool processing = juce::Time::getMillisecondCounter() - proc.lastProcessMs.load() < 300;
    const float amt = proc.apvts.getRawParameterValue (params::amount)->load();
    const float target = (! bypassed && processing && amt > 0.5f) ? 0.55f + 0.45f * juce::jlimit (0.0f, 1.0f, -avgShown / 15.0f) : 0.0f;
    const float newGlow = glow + 0.2f * (target - glow);
    if (std::abs (newGlow - glow) > 0.003f) { glow = newGlow; repaint (0, 0, getWidth(), 60); }

    repaint (226, 262, getWidth() - 226, 30);
    const int ok = proc.engine.meterModelOk.load (std::memory_order_relaxed);
    if (ok != modelOkShown) { modelOkShown = ok; repaint (0, 0, getWidth(), 60); }
}
