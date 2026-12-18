#pragma once
#include "PluginProcessor.h"
#include "Theme.h"

class VuMeter : public juce::Component
{
public:
    void setValue (float vu, bool grMode) { value = vu; gr = grMode; repaint(); }
    void paint (juce::Graphics&) override;
private:
    float value = 0.f; bool gr = true;
};

class FetEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit FetEditor (FetProcessor&);
    ~FetEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    struct Knob { juce::Slider s; juce::Label l; std::unique_ptr<SA> a; };
    void setupKnob (Knob&, const char* id, const juce::String& name, bool big);
    void setupChoice (juce::OwnedArray<juce::TextButton>&, const char* id, const juce::StringArray&, int group);

    FetProcessor& proc;
    FetLook look;
    Knob input, output, attack, release, mix;
    juce::OwnedArray<juce::TextButton> ratioBtns, meterBtns;
    juce::TextButton hpfBtn { "SC HPF" }, linkBtn { "LINK" };
    std::unique_ptr<BA> hpfA, linkA;
    VuMeter vu;
    float vuState = 0.f;
};
