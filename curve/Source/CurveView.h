#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"

class CurveView : public juce::Component, private juce::Timer
{
public:
    explicit CurveView (CurveProcessor&);
    ~CurveView() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    int getSelected() const { return selected; }
    void setSelected (int band, bool notify = true);
    std::function<void (int)> onSelect;

    int addBand (float freq, float gainDb);     // returns band index or -1 when all are used
    void deleteBand (int band);

    // Feed the analyzer and repaint once (used by the offline snapshot test).
    void updateNow() { timerCallback(); }

private:
    void timerCallback() override;

    juce::Rectangle<float> plotArea() const;
    float freqToX (double f) const;
    double xToFreq (float x) const;
    float dbToY (double db) const;
    double yToDb (float y) const;
    float specDbToY (float db) const;
    double range() const;
    juce::Point<float> bandPoint (int b) const;
    int hitTest (juce::Point<float>) const;
    void setParam (int band, const char* what, float value);
    void gesture (int band, const char* what, bool begin);
    void showBandMenu (int band);
    void analyse (const kcv::AnalyzerTap&, std::vector<float>& out);

    CurveProcessor& proc;
    int selected = -1, hover = -1, dragBand = -1;
    juce::Point<float> dragStart;
    float dragFreq0 = 0, dragGain0 = 0, dragQ0 = 1;

    static constexpr int kFftOrder = 13, kFftSize = 1 << kFftOrder;
    juce::dsp::FFT fft { kFftOrder };
    std::vector<float> window, fftBuf, specPre, specPost;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CurveView)
};
