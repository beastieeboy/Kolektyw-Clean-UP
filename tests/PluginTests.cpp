// Plugin-level tests: latency report, bypass null, state save/restore, editor snapshot.
#include <juce_audio_utils/juce_audio_utils.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"

static int failures = 0;
static void check (bool ok, const char* what)
{
    std::printf ("[%s] %s\n", ok ? " OK " : "FAIL", what);
    if (! ok) ++failures;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String outDir = argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName();

    KolektywCleanProcessor p;
    p.setPlayConfigDetails (2, 2, 48000.0, 256);
    p.setNonRealtime (true);
    p.prepareToPlay (48000.0, 256);
    check (p.getLatencySamples() == 0, "Reported latency = 0 samples");

    // bypass -> output == input after the glide
    {
        p.apvts.getParameter (kc::params::bypass)->setValueNotifyingHost (1.0f);
        juce::Random rnd (3);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        double maxd = 0;
        for (int blk = 0; blk < 400; ++blk)
        {
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 256; ++i) buf.setSample (c, i, rnd.nextFloat() * 0.2f - 0.1f);
            juce::AudioBuffer<float> ref (buf);
            p.processBlock (buf, midi);
            if (blk > 200)
                for (int c = 0; c < 2; ++c) for (int i = 0; i < 256; ++i)
                    maxd = juce::jmax (maxd, (double) std::abs (buf.getSample (c, i) - ref.getSample (c, i)));
        }
        std::printf ("    bypass max diff = %g\n", maxd);
        check (maxd == 0.0, "Bypass = bit-exact passthrough after glide");
        p.apvts.getParameter (kc::params::bypass)->setValueNotifyingHost (0.0f);
    }

    // state
    {
        p.apvts.getParameter (kc::params::amount)->setValueNotifyingHost (0.42f);
        juce::MemoryBlock mb; p.getStateInformation (mb);
        KolektywCleanProcessor q; q.setStateInformation (mb.getData(), (int) mb.getSize());
        const float v = q.apvts.getRawParameterValue (kc::params::amount)->load();
        std::printf ("    restored amount = %.1f\n", v);
        check (std::abs (v - 63.0f) < 0.2f, "State save/restore");   // 2.18+: range 0..150 %, 0.42 normalised = 63 %
    }

    // editor snapshot with some meter activity
    {
        juce::Random rnd (9);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        p.apvts.getParameter (kc::params::amount)->setValueNotifyingHost (0.8f);
        for (int blk = 0; blk < 330; ++blk)
        {
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 256; ++i)
                buf.setSample (c, i, (rnd.nextFloat() - 0.5f) * 0.01f + 0.2f * std::sin (0.05f * (blk * 256 + i)) * (blk < 200 ? 1.0f : 0.0f));
            p.processBlock (buf, midi);
        }
        std::printf ("    meter avg %.1f dB, vad %.2f\n", p.engine.meterAvgDb.load(), p.engine.meterVad.load());
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        for (int i = 0; i < 20; ++i)
        {
            if (auto* t = dynamic_cast<juce::Timer*> (ed.get())) t->timerCallback();
        }
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File f (outDir + "/editor.png");
        f.deleteFile();
        juce::FileOutputStream os (f);
        juce::PNGImageFormat().writeImageToStream (img, os);
        std::printf ("    snapshot -> %s\n", f.getFullPathName().toRawUTF8());
        check (img.isValid(), "Editor snapshot");
    }

    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL TESTS PASSED" : "SOME TESTS FAILED", failures);
    return failures == 0 ? 0 : 1;
}
