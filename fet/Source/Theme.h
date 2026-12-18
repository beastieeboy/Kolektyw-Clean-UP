#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace theme
{
const juce::Colour bg      { 0xff141518 };
const juce::Colour panel   { 0xff1e2024 };
const juce::Colour edge    { 0xff2c2f35 };
const juce::Colour text    { 0xffd9dbe0 };
const juce::Colour dim     { 0xff8a8f99 };
const juce::Colour accent  { 0xff38c6b4 };
const juce::Colour meterBg { 0xfff1e3c2 };
const juce::Colour needle  { 0xffc0392b };
}

struct FetLook : juce::LookAndFeel_V4
{
    FetLook()
    {
        setColour (juce::Label::textColourId, theme::text);
        setColour (juce::TextButton::buttonColourId, theme::panel);
        setColour (juce::TextButton::buttonOnColourId, theme::accent);
        setColour (juce::TextButton::textColourOffId, theme::dim);
        setColour (juce::TextButton::textColourOnId, theme::bg);
        setColour (juce::Slider::textBoxTextColourId, theme::text);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float a0, float a1, juce::Slider&) override
    {
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (6.f);
        const float rad = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
        const auto c = r.getCentre();
        const float ang = a0 + pos * (a1 - a0);

        // skala
        juce::Path arc;
        arc.addCentredArc (c.x, c.y, rad, rad, 0.f, a0, a1, true);
        g.setColour (theme::edge);
        g.strokePath (arc, juce::PathStrokeType (3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        juce::Path val;
        val.addCentredArc (c.x, c.y, rad, rad, 0.f, a0, ang, true);
        g.setColour (theme::accent);
        g.strokePath (val, juce::PathStrokeType (3.f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // gałka (metal)
        const float kr = rad * 0.78f;
        juce::ColourGradient grad (juce::Colour (0xff4a4e56), c.x, c.y - kr,
                                   juce::Colour (0xff1a1c20), c.x, c.y + kr, false);
        g.setGradientFill (grad);
        g.fillEllipse (c.x - kr, c.y - kr, 2 * kr, 2 * kr);
        g.setColour (juce::Colour (0xff5b606a));
        g.drawEllipse (c.x - kr, c.y - kr, 2 * kr, 2 * kr, 1.2f);

        juce::Path ptr;
        ptr.addRoundedRectangle (-1.8f, -kr * 0.92f, 3.6f, kr * 0.5f, 1.5f);
        g.setColour (theme::text);
        g.fillPath (ptr, juce::AffineTransform::rotation (ang).translated (c.x, c.y));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (1.5f);
        const bool on = b.getToggleState();
        g.setColour (on ? theme::accent : (over || down ? theme::edge.brighter (0.1f) : theme::panel));
        g.fillRoundedRectangle (r, 4.f);
        g.setColour (on ? theme::accent.brighter (0.3f) : theme::edge);
        g.drawRoundedRectangle (r, 4.f, 1.f);
    }
};
