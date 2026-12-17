#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace kc::params
{
    inline constexpr const char* amount  = "amount";
    inline constexpr const char* bypass  = "bypass";
    inline constexpr const char* fft     = "fft";
    inline constexpr const char* release = "release";
    inline constexpr const char* brutal  = "brutal";
    inline constexpr const char* lowkeep = "lowkeep";
    inline constexpr const char* toptame = "toptame";
    inline constexpr const char* look    = "lookahead";
    inline constexpr const char* style   = "style";
    inline constexpr const char* output  = "output";
    inline constexpr const char* clamp   = "safeclamp";

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { amount, 1 }, "Clean Amount",
                   NormalisableRange<float> (0.0f, 150.0f, 0.1f), 83.0f,
                   AudioParameterFloatAttributes().withLabel ("%")
                       .withStringFromValueFunction ([] (float v, int) { return String (v, 0) + " %  (-" + String (v * 0.24f, 0) + " dB)"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { bypass, 1 }, "Bypass", false));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { fft, 1 }, "FFT (fine bands)", true));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { brutal, 1 }, "Brutal (-40 dB, harder cut)", false));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { lowkeep, 1 }, "Low 120 (no cut below 120 Hz)", true));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { toptame, 1 }, "Top calm (7-12 kHz rustle)", true));
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { style, 1 }, "Style",
                   StringArray { "Klasyczny", "Gladki", "Spokojny" }, 1));
        l.add (std::make_unique<AudioParameterChoice> (ParameterID { look, 1 }, "Lookahead",
                   StringArray { "0 ms", "1 ms", "2 ms", "3 ms" }, 0));
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { release, 1 }, "Release (fast - soft)",
                   NormalisableRange<float> (0.0f, 100.0f, 1.0f), 20.0f,
                   AudioParameterFloatAttributes().withLabel ("%")
                       .withStringFromValueFunction ([] (float v, int) { return v < 15 ? String ("szybko ") + String (v, 0) : (v > 85 ? String ("miekko ") + String (v, 0) : String (v, 0)); })));
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { output, 1 }, "Output",
                   NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                   AudioParameterFloatAttributes().withLabel ("dB")
                       .withStringFromValueFunction ([] (float v, int) { return (v > 0 ? "+" : "") + String (v, 1) + " dB"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { clamp, 1 }, "Safety clamp (never louder than input)", true));
        return l;
    }
}
