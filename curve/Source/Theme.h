#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace kcv::theme
{
    inline const juce::Colour bg       { 0xff0f1216 };
    inline const juce::Colour plot     { 0xff13171c };
    inline const juce::Colour grid     { 0xff222831 };
    inline const juce::Colour gridHi   { 0xff313945 };
    inline const juce::Colour panel    { 0xff1a1f26 };
    inline const juce::Colour panelHi  { 0xff252c36 };
    inline const juce::Colour text     { 0xffe6e9ee };
    inline const juce::Colour textDim  { 0xff8a93a0 };
    inline const juce::Colour accent   { 0xff38d9a9 };
    inline const juce::Colour curve    { 0xfff1f3f5 };
    inline const juce::Colour preSpec  { 0xff3b4a5c };
    inline const juce::Colour postSpec { 0xff5e7fa3 };
    inline const juce::Colour danger   { 0xfffa5252 };

    inline juce::Colour band (int i)
    {
        static const juce::uint32 c[] = { 0xffff6b6b, 0xffffa94d, 0xffffd43b, 0xffa9e34b, 0xff51cf66, 0xff38d9a9,
                                          0xff3bc9db, 0xff4dabf7, 0xff748ffc, 0xff9775fa, 0xffda77f2, 0xfff783ac };
        return juce::Colour (c[(size_t) (i % 12)]);
    }

    struct LookAndFeel : juce::LookAndFeel_V4
    {
        LookAndFeel()
        {
            setColour (juce::ResizableWindow::backgroundColourId, bg);
            setColour (juce::ComboBox::backgroundColourId, panelHi);
            setColour (juce::ComboBox::outlineColourId, grid);
            setColour (juce::ComboBox::textColourId, text);
            setColour (juce::ComboBox::arrowColourId, textDim);
            setColour (juce::PopupMenu::backgroundColourId, panel);
            setColour (juce::PopupMenu::textColourId, text);
            setColour (juce::PopupMenu::highlightedBackgroundColourId, panelHi);
            setColour (juce::TextButton::buttonColourId, panelHi);
            setColour (juce::TextButton::buttonOnColourId, accent.withAlpha (0.85f));
            setColour (juce::TextButton::textColourOffId, text);
            setColour (juce::TextButton::textColourOnId, bg);
            setColour (juce::Slider::textBoxTextColourId, text);
            setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
            setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
            setColour (juce::Label::textColourId, text);
            setColour (juce::TooltipWindow::backgroundColourId, panel);
            setColour (juce::TooltipWindow::textColourId, text);
        }

        void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
        {
            const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (4.f);
            const float rad = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
            const auto c = r.getCentre();
            const juce::Colour col = s.findColour (juce::Slider::rotarySliderFillColourId);

            juce::Path track;
            track.addCentredArc (c.x, c.y, rad - 3.f, rad - 3.f, 0.f, a0, a1, true);
            g.setColour (grid);
            g.strokePath (track, juce::PathStrokeType (3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            const bool bipolar = s.getMinimum() < 0 && s.getMaximum() > 0;
            const float from = bipolar ? (a0 + a1) * 0.5f : a0;
            const float to = a0 + pos * (a1 - a0);
            juce::Path val;
            val.addCentredArc (c.x, c.y, rad - 3.f, rad - 3.f, 0.f, juce::jmin (from, to), juce::jmax (from, to), true);
            g.setColour (col);
            g.strokePath (val, juce::PathStrokeType (3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            g.setColour (panelHi);
            g.fillEllipse (juce::Rectangle<float> (rad * 1.3f, rad * 1.3f).withCentre (c));
            juce::Path tick;
            tick.addRoundedRectangle (-1.25f, -rad * 0.62f, 2.5f, rad * 0.3f, 1.f);
            g.setColour (text);
            g.fillPath (tick, juce::AffineTransform::rotation (to).translated (c));
        }

        juce::Font getComboBoxFont (juce::ComboBox&) override { return juce::FontOptions (13.f); }
        juce::Font getTextButtonFont (juce::TextButton&, int) override { return juce::FontOptions (13.f, juce::Font::bold); }
    };
}
