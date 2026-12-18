#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace pid
{
inline constexpr const char* input   = "input";
inline constexpr const char* output  = "output";
inline constexpr const char* attack  = "attack";
inline constexpr const char* release = "release";
inline constexpr const char* ratio   = "ratio";
inline constexpr const char* mix     = "mix";
inline constexpr const char* schpf   = "schpf";
inline constexpr const char* link    = "link";
inline constexpr const char* meter   = "meter";
}

inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto db = AudioParameterFloatAttributes().withLabel ("dB")
                  .withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; });
    auto knob = AudioParameterFloatAttributes()
                  .withStringFromValueFunction ([] (float v, int) { return String (v, 1); });
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { pid::input, 1 }, "Input",
        NormalisableRange<float> (-20.f, 40.f, 0.1f), 0.f, db));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { pid::output, 1 }, "Output",
        NormalisableRange<float> (-30.f, 12.f, 0.1f), 0.f, db));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { pid::attack, 1 }, "Attack",
        NormalisableRange<float> (1.f, 7.f, 0.01f), 3.f, knob));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { pid::release, 1 }, "Release",
        NormalisableRange<float> (1.f, 7.f, 0.01f), 5.f, knob));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { pid::ratio, 1 }, "Ratio",
        StringArray { "4", "8", "12", "20", "All" }, 0));
    l.add (std::make_unique<AudioParameterFloat> (ParameterID { pid::mix, 1 }, "Mix",
        NormalisableRange<float> (0.f, 100.f, 0.1f), 100.f, AudioParameterFloatAttributes().withLabel ("%")
            .withStringFromValueFunction ([] (float v, int) { return String (juce::roundToInt (v)) + " %"; })));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { pid::schpf, 1 }, "SC HPF", false));
    l.add (std::make_unique<AudioParameterBool> (ParameterID { pid::link, 1 }, "Stereo Link", true));
    l.add (std::make_unique<AudioParameterChoice> (ParameterID { pid::meter, 1 }, "Meter",
        StringArray { "GR", "Output" }, 0));
    return l;
}
