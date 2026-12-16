#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "CleanEngine.h"
#include "Params.h"

class KolektywCleanProcessor : public juce::AudioProcessor
{
public:
    KolektywCleanProcessor();
    ~KolektywCleanProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Kolektyw Clean"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorParameter* getBypassParameter() const override { return bypassParam; }

    juce::AudioProcessorValueTreeState apvts;
    kc::CleanEngine engine;
    std::atomic<float> cpuLoad { 0.0f };
    std::atomic<juce::uint32> lastProcessMs { 0 };   // for the 'active' glow   // fraction of block time, smoothed

private:
    std::atomic<float>* amountParam = nullptr;
    juce::AudioParameterBool* bypassParam = nullptr;
    std::atomic<float>* fftParam = nullptr;
    std::atomic<float>* releaseParam = nullptr;
    std::atomic<float>* brutalParam = nullptr;
    std::atomic<float>* lowParam = nullptr;
    std::atomic<float>* topParam = nullptr;
    std::atomic<float>* outParam = nullptr;
    std::atomic<float>* clampParam = nullptr;
    juce::SmoothedValue<float> outGain { 1.0f };
    std::atomic<float>* lookParam = nullptr;
    std::atomic<float>* styleParam = nullptr;
    double fs = 48000.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KolektywCleanProcessor)
};
