#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "CurveView.h"
#include "Theme.h"

class CurveEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit CurveEditor (CurveProcessor&);
    ~CurveEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    CurveView& getCurve() { return curve; }

private:
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using CA = juce::AudioProcessorValueTreeState::ComboBoxAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;

    void timerCallback() override;
    void bindBand (int band);
    void setupKnob (juce::Slider&, juce::Label&, const juce::String& name);
    void updateBandEnablement();

    CurveProcessor& proc;
    kcv::theme::LookAndFeel lnf;
    juce::TooltipWindow tips { this, 600 };

    CurveView curve;

    // top bar
    juce::ComboBox analyzerBox, rangeBox;
    juce::Slider outKnob, scaleKnob;
    juce::Label outLabel, scaleLabel;
    juce::TextButton bypassBtn { "BYPASS" };
    std::unique_ptr<SA> outAtt, scaleAtt;
    std::unique_ptr<BA> bypassAtt;

    // selected band panel
    int bound = -2;
    juce::Label bandTitle, hint;
    juce::TextButton onBtn { "ON" }, listenBtn { "LISTEN" }, deleteBtn { "DELETE" };
    juce::ComboBox typeBox, slopeBox, placeBox;
    juce::Slider freqKnob, gainKnob, qKnob;
    juce::Label freqLabel, gainLabel, qLabel, typeLabel, slopeLabel, placeLabel;
    std::unique_ptr<SA> freqAtt, gainAtt, qAtt;
    std::unique_ptr<CA> typeAtt, slopeAtt, placeAtt;
    std::unique_ptr<BA> onAtt;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CurveEditor)
};
