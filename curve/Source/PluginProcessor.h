#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "EqDsp.h"
#include <atomic>

namespace kcv
{
    // Single-writer ring of mono samples for the analyzer. The UI copies the newest N samples;
    // an occasional torn read only shows up as one slightly wrong analyzer frame.
    struct AnalyzerTap
    {
        static constexpr int kSize = 1 << 15;
        std::array<float, kSize> buf {};
        std::atomic<int> write { 0 };

        void push (const float* l, const float* r, int n)
        {
            int w = write.load (std::memory_order_relaxed);
            for (int i = 0; i < n; ++i)
            {
                buf[(size_t) w] = r != nullptr ? 0.5f * (l[i] + r[i]) : l[i];
                w = (w + 1) & (kSize - 1);
            }
            write.store (w, std::memory_order_release);
        }
        void copyLatest (float* dst, int n) const
        {
            const int w = write.load (std::memory_order_acquire);
            for (int i = 0; i < n; ++i)
                dst[i] = buf[(size_t) ((w - n + i) & (kSize - 1))];
        }
    };
}

class CurveProcessor : public juce::AudioProcessor
{
public:
    CurveProcessor();
    ~CurveProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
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

    juce::AudioProcessorValueTreeState apvts;

    // UI helpers ------------------------------------------------------------
    kcv::BandSpec targetSpec (int band) const;              // from the parameters (unsmoothed)
    bool bandUsed (int band) const;
    bool bandOn (int band) const;
    float gainScale() const;
    double currentSampleRate() const { return sr > 0 ? sr : 48000.0; }

    kcv::AnalyzerTap preTap, postTap;
    std::atomic<int> listenBand { -1 };                       // band being soloed from the UI, -1 = none

    juce::ValueTree uiState { "UI" };                         // analyzer mode, display range (saved with the session)

private:
    struct BandParams
    {
        std::atomic<float>* used = nullptr; std::atomic<float>* on = nullptr; std::atomic<float>* type = nullptr;
        std::atomic<float>* freq = nullptr; std::atomic<float>* gain = nullptr; std::atomic<float>* q = nullptr;
        std::atomic<float>* slope = nullptr; std::atomic<float>* place = nullptr;
    };
    struct BandRuntime
    {
        kcv::BandSpec cur;        // smoothed spec currently applied
        bool  curActive = false;  // structure in 'cur' is live
        float mix = 0.f;          // 0..1 crossfade for on/off and structural changes
        kcv::Design d;
        std::array<std::array<kcv::SectionState, kcv::kMaxSections>, 2> st {};
        void resetState() { for (auto& ch : st) for (auto& s : ch) s.reset(); }
    };

    void processEq (juce::AudioBuffer<float>&, int start, int n);

    std::array<BandParams, kcv::kNumBands> bp {};
    std::array<BandRuntime, kcv::kNumBands> rt {};
    std::atomic<float>* pOut = nullptr; std::atomic<float>* pScale = nullptr; std::atomic<float>* pBypass = nullptr;

    double sr = 0;
    float smoothCoef = 0.f;     // per sub-block one-pole coefficient for freq/gain/q
    float mixStep = 0.f;        // per sample
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> outGain;
    juce::SmoothedValue<float> bypassMix;   // 1 = processed, 0 = dry
    juce::AudioBuffer<float> dryBuf;
    std::array<kcv::SectionState, 2> listenState {};
    int lastListen = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CurveProcessor)
};
