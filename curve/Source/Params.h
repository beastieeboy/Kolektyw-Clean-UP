#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace kcv
{
    constexpr int kNumBands = 12;

    enum class BandType { Bell = 0, LowShelf, HighShelf, LowCut, HighCut, Notch, BandPass, TiltShelf };
    enum class Placement { Stereo = 0, Left, Right, Mid, Side };

    inline const juce::StringArray& typeNames()
    {
        static const juce::StringArray n { "Bell", "Low Shelf", "High Shelf", "Low Cut", "High Cut", "Notch", "Band Pass", "Tilt Shelf" };
        return n;
    }
    inline const juce::StringArray& slopeNames()
    {
        static const juce::StringArray n { "6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "36 dB/oct", "48 dB/oct", "72 dB/oct", "96 dB/oct" };
        return n;
    }
    inline int slopeOrder (int slopeIndex)
    {
        static const int o[] = { 1, 2, 3, 4, 6, 8, 12, 16 };
        return o[juce::jlimit (0, 7, slopeIndex)];
    }
    inline const juce::StringArray& placementNames()
    {
        static const juce::StringArray n { "Stereo", "Left", "Right", "Mid", "Side" };
        return n;
    }

    inline bool typeHasGain (BandType t)
    {
        return t == BandType::Bell || t == BandType::LowShelf || t == BandType::HighShelf || t == BandType::TiltShelf;
    }
    inline bool typeHasSlope (BandType t) { return t == BandType::LowCut || t == BandType::HighCut; }

    // Parameter IDs. Bands are numbered from 1 in IDs and names.
    inline juce::String bid (int band, const char* what) { return "b" + juce::String (band + 1) + "_" + what; }
    namespace id
    {
        inline const juce::String outGain   { "out_gain" };
        inline const juce::String gainScale { "gain_scale" };
        inline const juce::String bypass    { "bypass" };
    }

    constexpr float kDefaultFreqs[kNumBands] = { 40.f, 80.f, 160.f, 315.f, 630.f, 1250.f, 2500.f, 4000.f, 6300.f, 9000.f, 12500.f, 16000.f };

    inline juce::NormalisableRange<float> freqRange()
    {
        juce::NormalisableRange<float> r (10.f, 30000.f,
            [] (float s, float e, float t) { return s * std::pow (e / s, t); },
            [] (float s, float e, float v) { return std::log (v / s) / std::log (e / s); });
        return r;
    }
    inline juce::NormalisableRange<float> qRange()
    {
        juce::NormalisableRange<float> r (0.025f, 40.f,
            [] (float s, float e, float t) { return s * std::pow (e / s, t); },
            [] (float s, float e, float v) { return std::log (v / s) / std::log (e / s); });
        return r;
    }

    inline juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
    {
        using namespace juce;
        AudioProcessorValueTreeState::ParameterLayout l;
        int ver = 1;

        auto fmtHz = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
        {
            return v >= 1000.f ? String (v / 1000.f, v >= 10000.f ? 1 : 2) + " kHz" : String (v, v < 100.f ? 1 : 0) + " Hz";
        });
        auto fmtDb = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
        {
            return (v > 0.f ? "+" : "") + String (v, 1) + " dB";
        });
        auto fmtQ = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
        {
            return String (v, v < 1.f ? 3 : 2);
        });

        for (int b = 0; b < kNumBands; ++b)
        {
            const String n = "Band " + String (b + 1) + " ";
            auto grp = std::make_unique<AudioProcessorParameterGroup> ("band" + String (b + 1), "Band " + String (b + 1), "|");
            grp->addChild (std::make_unique<AudioParameterBool> (ParameterID { bid (b, "used"), ver }, n + "Used", false));
            grp->addChild (std::make_unique<AudioParameterBool> (ParameterID { bid (b, "on"), ver }, n + "On", true));
            grp->addChild (std::make_unique<AudioParameterChoice> (ParameterID { bid (b, "type"), ver }, n + "Type", typeNames(), 0));
            grp->addChild (std::make_unique<AudioParameterFloat> (ParameterID { bid (b, "freq"), ver }, n + "Freq", freqRange(), kDefaultFreqs[b], fmtHz));
            grp->addChild (std::make_unique<AudioParameterFloat> (ParameterID { bid (b, "gain"), ver }, n + "Gain", NormalisableRange<float> (-30.f, 30.f, 0.01f), 0.f, fmtDb));
            grp->addChild (std::make_unique<AudioParameterFloat> (ParameterID { bid (b, "q"), ver }, n + "Q", qRange(), 1.f, fmtQ));
            grp->addChild (std::make_unique<AudioParameterChoice> (ParameterID { bid (b, "slope"), ver }, n + "Slope", slopeNames(), 3));
            grp->addChild (std::make_unique<AudioParameterChoice> (ParameterID { bid (b, "place"), ver }, n + "Placement", placementNames(), 0));
            l.add (std::move (grp));
        }

        l.add (std::make_unique<AudioParameterFloat> (ParameterID { id::outGain, ver }, "Output Gain", NormalisableRange<float> (-36.f, 36.f, 0.01f), 0.f, fmtDb));
        l.add (std::make_unique<AudioParameterFloat> (ParameterID { id::gainScale, ver }, "Gain Scale", NormalisableRange<float> (0.f, 200.f, 0.1f), 100.f,
                   AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (v, 0) + " %"; })));
        l.add (std::make_unique<AudioParameterBool> (ParameterID { id::bypass, ver }, "Bypass", false));
        return l;
    }
}
