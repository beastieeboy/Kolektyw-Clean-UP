#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace kc::params
{
    inline constexpr const char* amount  = "amount";
    inline constexpr const char* protect = "protect";
    inline constexpr const char* bypass  = "bypass";

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { amount, 1 }, "Clean Amount",
                   NormalisableRange<float> (0.0f, 100.0f, 0.1f), 65.0f,
                   AudioParameterFloatAttributes().withLabel ("%")
                       .withStringFromValueFunction ([] (float v, int) { return String (v, 0) + " %"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { protect, 1 }, "Transient Protect", false));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { bypass, 1 }, "Bypass", false));
        return l;
    }
}
