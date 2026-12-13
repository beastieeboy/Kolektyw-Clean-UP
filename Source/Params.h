#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace kc::params
{
    inline constexpr const char* amount  = "amount";
    inline constexpr const char* bypass  = "bypass";
    inline constexpr const char* fft     = "fft";

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { amount, 1 }, "Clean Amount",
                   NormalisableRange<float> (0.0f, 100.0f, 0.1f), 50.0f,
                   AudioParameterFloatAttributes().withLabel ("%")
                       .withStringFromValueFunction ([] (float v, int) { return String (v, 0) + " %  (-" + String (v * 0.4f, 0) + " dB)"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { bypass, 1 }, "Bypass", false));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { fft, 1 }, "FFT (fine bands)", false));
        return l;
    }
}
