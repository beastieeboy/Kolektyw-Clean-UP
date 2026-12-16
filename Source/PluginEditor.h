#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "Theme.h"

class KcLookAndFeel : public juce::LookAndFeel_V4
{
public:
    KcLookAndFeel();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider&) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
};

class ReductionDisplay : public juce::Component
{
public:
    explicit ReductionDisplay (kc::CleanEngine& e) : engine (e) {}
    void paint (juce::Graphics&) override;
    void tick();
private:
    kc::CleanEngine& engine;
    std::array<float, kc::CleanEngine::numBands> shown {};
};

class KolektywCleanEditor : public juce::AudioProcessorEditor, public juce::Timer
{
public:
    explicit KolektywCleanEditor (KolektywCleanProcessor&);
    ~KolektywCleanEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    void timerCallback() override;

private:

    KolektywCleanProcessor& proc;
    KcLookAndFeel lnf;
    juce::Slider amount;
    juce::ToggleButton bypass { "BYPASS" };
    juce::ToggleButton fftBtn { "FFT" };
    juce::ToggleButton brutalBtn { "BRUTAL" };
    juce::ToggleButton lowBtn { "LOW 120" };
    juce::ToggleButton topBtn { "TOP CALM" };
    juce::ComboBox lookBox, styleBox;
    juce::Label lookLbl;
    juce::Slider releaseSl, outSl;
    ReductionDisplay display;
    juce::AudioProcessorValueTreeState::SliderAttachment amountAtt;
    juce::AudioProcessorValueTreeState::ButtonAttachment bypassAtt;
    juce::AudioProcessorValueTreeState::ButtonAttachment fftAtt;
    juce::AudioProcessorValueTreeState::SliderAttachment releaseAtt, outAtt;
    juce::AudioProcessorValueTreeState::ButtonAttachment brutalAtt;
    juce::AudioProcessorValueTreeState::ButtonAttachment lowAtt;
    juce::AudioProcessorValueTreeState::ButtonAttachment topAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> lookAtt, styleAtt;
    float avgShown = 0.0f, vadShown = 0.0f, cpuShown = 0.0f, glow = 0.0f;
    int modelOkShown = 1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KolektywCleanEditor)
};
