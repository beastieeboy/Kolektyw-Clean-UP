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

    // 2.25 (RC 19.12, same voice loss as DeFeedback): knob 65 % = engine 0.35 (old 35 %), 100 % = 0.60,
    // 150 % = 1.50 (old max). Curve 0.6*(k/100)^1.25 up to 100 %, then linear to 1.5 at 150 %.
    inline float knobToEngine (float pct) noexcept
    {
        pct = juce::jlimit (0.0f, 150.0f, pct);
        if (pct <= 100.0f) return 0.6f * std::pow (pct * 0.01f, 1.25f);
        return 0.6f + (pct - 100.0f) * (0.9f / 50.0f);
    }

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout l;
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { amount, 1 }, "Clean Amount",
                   NormalisableRange<float> (0.0f, 150.0f, 0.1f), 65.0f,
                   AudioParameterFloatAttributes().withLabel ("%")
                       .withStringFromValueFunction ([] (float v, int) { return String (v, 0) + " %  (-" + String (knobToEngine (v) * 24.0f, 0) + " dB)"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { bypass, 1 }, "Bypass", false));
        // 2.21 (G. 17.12 "wywal parametry, którymi się kręci"): FFT, style, LOW 120, TOP CALM, release,
        // lookahead, brutal and safety clamp are fixed inside the processor (2.20 defaults)
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { output, 1 }, "Output",
                   NormalisableRange<float> (-12.0f, 12.0f, 0.1f), 0.0f,
                   AudioParameterFloatAttributes().withLabel ("dB")
                       .withStringFromValueFunction ([] (float v, int) { return (v > 0 ? "+" : "") + String (v, 1) + " dB"; })));
        return l;
    }
}
