// Offline tests for Kolektyw Curve: measured response vs. design, null test, placement,
// bypass, modulation safety and an editor snapshot (PNG) for visual checking.
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cstdio>

using namespace kcv;

static int failures = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

static constexpr double fs = 48000.0;
static constexpr int block = 256;

static void setP (CurveProcessor& p, const juce::String& pid, float v)
{
    auto* prm = p.apvts.getParameter (pid);
    prm->setValueNotifyingHost (prm->convertTo0to1 (v));
}
static void clearBands (CurveProcessor& p)
{
    for (int b = 0; b < kNumBands; ++b) setP (p, bid (b, "used"), 0.f);
    setP (p, id::bypass, 0.f); setP (p, id::outGain, 0.f); setP (p, id::gainScale, 100.f);
}
static void setBand (CurveProcessor& p, int b, BandType t, float f, float g, float q, int slope = 3, Placement pl = Placement::Stereo)
{
    setP (p, bid (b, "used"), 1.f); setP (p, bid (b, "on"), 1.f);
    setP (p, bid (b, "type"), (float) (int) t); setP (p, bid (b, "freq"), f); setP (p, bid (b, "gain"), g);
    setP (p, bid (b, "q"), q); setP (p, bid (b, "slope"), (float) slope); setP (p, bid (b, "place"), (float) (int) pl);
}

// Runs a stereo sine through the processor (after settling) and returns gain in dB per channel.
static std::pair<double, double> measure (CurveProcessor& p, double freq, float ampL = 0.25f, float ampR = 0.25f)
{
    p.prepareToPlay (fs, block);
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    const int settle = (int) (fs * 0.5), meas = (int) (fs * 0.5);
    double ph = 0, inL = 0, inR = 0, outL = 0, outR = 0;
    const double dph = juce::MathConstants<double>::twoPi * freq / fs;
    for (int pos = 0; pos < settle + meas; pos += block)
    {
        for (int i = 0; i < block; ++i)
        {
            const float s = (float) std::sin (ph); ph += dph;
            buf.setSample (0, i, ampL * s); buf.setSample (1, i, ampR * s);
        }
        const bool m = pos >= settle;
        if (m) for (int i = 0; i < block; ++i) { inL += juce::square (buf.getSample (0, i)); inR += juce::square (buf.getSample (1, i)); }
        p.processBlock (buf, midi);
        if (m) for (int i = 0; i < block; ++i) { outL += juce::square (buf.getSample (0, i)); outR += juce::square (buf.getSample (1, i)); }
    }
    auto db = [] (double o, double i) { return i > 0 ? 10.0 * std::log10 (std::max (o, 1e-30) / i) : 0.0; };
    return { db (outL, inL), db (outR, inR) };
}

static void responseTests (CurveProcessor& p)
{
    struct Case { BandType t; float f, g, q; int slope; const char* name; };
    const Case cases[] = {
        { BandType::Bell, 1000.f, 6.f, 1.f, 3, "Bell +6 1k Q1" },
        { BandType::Bell, 250.f, -12.f, 4.f, 3, "Bell -12 250 Q4" },
        { BandType::LowShelf, 200.f, 6.f, 0.707f, 3, "LowShelf +6 200" },
        { BandType::HighShelf, 5000.f, -6.f, 0.707f, 3, "HighShelf -6 5k" },
        { BandType::TiltShelf, 1000.f, 6.f, 0.707f, 3, "Tilt +6 1k" },
        { BandType::LowCut, 100.f, 0.f, 0.707f, 3, "LowCut 100 24dB" },
        { BandType::LowCut, 100.f, 0.f, 0.707f, 2, "LowCut 100 18dB" },
        { BandType::HighCut, 8000.f, 0.f, 0.707f, 5, "HighCut 8k 48dB" },
        { BandType::HighCut, 2000.f, 0.f, 2.f, 1, "HighCut 2k 12dB Q2" },
        { BandType::Notch, 1000.f, 0.f, 8.f, 3, "Notch 1k Q8" },
        { BandType::BandPass, 1000.f, 0.f, 2.f, 3, "BandPass 1k Q2" },
    };
    const double probes[] = { 40, 100, 250, 1000, 2000, 5000, 8000, 15000 };
    for (const auto& c : cases)
    {
        clearBands (p);
        setBand (p, 0, c.t, c.f, c.g, c.q, c.slope);
        const auto d = design (p.targetSpec (0), fs);
        double worst = 0;
        for (double f : probes)
        {
            const double want = d.magnitudeDb (f, fs);
            if (want < -70) continue;   // below the measurement floor of a 0.5 s sine
            const auto got = measure (p, f);
            worst = std::max (worst, std::abs (got.first - want));
        }
        check (worst < 0.05, juce::String (c.name) + ": measured vs curve, worst " + juce::String (worst, 4) + " dB");
    }

    // Absolute anchors (independent of the design code).
    clearBands (p); setBand (p, 0, BandType::Bell, 1000.f, 6.f, 1.f);
    check (std::abs (measure (p, 1000).first - 6.0) < 0.05, "Bell centre = +6.00 dB");
    clearBands (p); setBand (p, 0, BandType::HighCut, 1000.f, 0.f, 0.7071f, 3);
    check (std::abs (measure (p, 1000).first + 3.01) < 0.05, "Butterworth 24 dB cut = -3.01 dB at corner");
    const double oct = measure (p, 2000).first;
    check (oct < -22.0 && oct > -26.0, "24 dB/oct one octave above: " + juce::String (oct, 2) + " dB");
    clearBands (p); setBand (p, 0, BandType::TiltShelf, 1000.f, 6.f, 0.707f);
    const double lo = measure (p, 30).first, hi = measure (p, 18000).first;
    check (std::abs (lo + 3.0) < 0.2 && std::abs (hi - 3.0) < 0.3, "Tilt +6: low " + juce::String (lo, 2) + ", high " + juce::String (hi, 2));
}

static void nullAndBypass (CurveProcessor& p)
{
    clearBands (p);
    p.prepareToPlay (fs, block);
    juce::Random rnd (1);
    juce::AudioBuffer<float> buf (2, block), ref (2, block);
    juce::MidiBuffer midi;
    float maxDiff = 0;
    for (int k = 0; k < 200; ++k)
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample (c, i, rnd.nextFloat() * 2.f - 1.f);
        ref.makeCopyOf (buf);
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) maxDiff = std::max (maxDiff, std::abs (buf.getSample (c, i) - ref.getSample (c, i)));
    }
    check (maxDiff == 0.f, "Null test (no bands): bit-exact, max diff " + juce::String (maxDiff));

    setBand (p, 0, BandType::Bell, 1000.f, 12.f, 1.f);
    setP (p, id::bypass, 1.f);
    p.prepareToPlay (fs, block);
    maxDiff = 0;
    for (int k = 0; k < 50; ++k)
    {
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample (c, i, rnd.nextFloat() * 2.f - 1.f);
        ref.makeCopyOf (buf);
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) maxDiff = std::max (maxDiff, std::abs (buf.getSample (c, i) - ref.getSample (c, i)));
    }
    check (maxDiff == 0.f, "Bypass: bit-exact, max diff " + juce::String (maxDiff));
}

static void placementTests (CurveProcessor& p)
{
    clearBands (p); setBand (p, 0, BandType::Bell, 1000.f, 6.f, 1.f, 3, Placement::Mid);
    auto m = measure (p, 1000, 0.25f, 0.25f);        // pure mid
    check (std::abs (m.first - 6) < 0.05 && std::abs (m.second - 6) < 0.05, "Mid band on mid signal: +6/+6");
    m = measure (p, 1000, 0.25f, -0.25f);           // pure side
    check (std::abs (m.first) < 0.01 && std::abs (m.second) < 0.01, "Mid band on side signal: 0/0");
    clearBands (p); setBand (p, 0, BandType::Bell, 1000.f, -6.f, 1.f, 3, Placement::Right);
    m = measure (p, 1000);
    check (std::abs (m.first) < 0.01 && std::abs (m.second + 6) < 0.05, "Right band: L 0, R -6 (" + juce::String (m.second, 2) + ")");
    clearBands (p); setBand (p, 0, BandType::Bell, 1000.f, 6.f, 1.f); setP (p, id::gainScale, 50.f);
    check (std::abs (measure (p, 1000).first - 3) < 0.05, "Gain scale 50 %: +6 -> +3");
    clearBands (p); setP (p, id::outGain, -6.f);
    check (std::abs (measure (p, 1000).first + 6) < 0.02, "Output -6 dB");
}

static void modulationTest (CurveProcessor& p)
{
    clearBands (p);
    setBand (p, 0, BandType::Bell, 100.f, 18.f, 8.f);
    setBand (p, 1, BandType::LowCut, 30.f, 0.f, 3.f, 7);
    p.prepareToPlay (fs, block);
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    juce::Random rnd (7);
    float peak = 0; bool finite = true;
    for (int k = 0; k < 2000; ++k)
    {
        // Wild automation: frequency jumps every block, type/slope/placement flips.
        setP (p, bid (0, "freq"), 20.f * std::pow (1000.f, rnd.nextFloat()));
        setP (p, bid (0, "q"), 0.1f * std::pow (300.f, rnd.nextFloat()));
        if (k % 37 == 0) setP (p, bid (0, "type"), (float) (rnd.nextInt (8)));
        if (k % 53 == 0) setP (p, bid (1, "slope"), (float) rnd.nextInt (8));
        if (k % 41 == 0) setP (p, bid (0, "place"), (float) rnd.nextInt (5));
        if (k % 29 == 0) setP (p, bid (0, "on"), (float) rnd.nextInt (2));
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) buf.setSample (c, i, 0.1f * (rnd.nextFloat() * 2.f - 1.f));
        p.processBlock (buf, midi);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i)
        {
            const float v = buf.getSample (c, i);
            finite = finite && std::isfinite (v);
            peak = std::max (peak, std::abs (v));
        }
    }
    check (finite && peak < 20.f, "Random automation: finite, peak " + juce::String (peak, 2) + " (input 0.1, +18 dB Q8 boost)");

    // CPU: 12 bands, 96 dB cuts, stereo.
    clearBands (p);
    for (int b = 0; b < kNumBands; ++b)
        setBand (p, b, b % 2 ? BandType::Bell : BandType::HighCut, 100.f * (float) (b + 1), 3.f, 1.f, 7, (Placement) (b % 5));
    p.prepareToPlay (fs, block);
    const int blocks = (int) (fs * 10 / block);
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    for (int k = 0; k < blocks; ++k) p.processBlock (buf, midi);
    const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
    std::printf ("INFO  CPU: 10 s stereo @48k, 12 bands (6x96 dB cuts) = %.1f ms (%.2f %% of real time)\n", ms, ms / 100.0);
}

static void snapshot (CurveProcessor& p, const juce::File& outDir)
{
    clearBands (p);
    setBand (p, 0, BandType::LowCut, 70.f, 0.f, 0.707f, 3);
    setBand (p, 1, BandType::Bell, 220.f, -4.5f, 1.4f);
    setBand (p, 2, BandType::Bell, 2800.f, 3.f, 0.8f, 3, Placement::Mid);
    setBand (p, 3, BandType::Notch, 6300.f, 0.f, 12.f);
    setBand (p, 4, BandType::HighShelf, 10000.f, 2.5f, 0.707f);
    setBand (p, 5, BandType::Bell, 600.f, 2.f, 2.f); setP (p, bid (5, "on"), 0.f);
    p.prepareToPlay (fs, block);

    // Pink-ish noise for the analyzer.
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    juce::Random rnd (3);
    float b0 = 0, b1 = 0, b2 = 0;
    std::unique_ptr<CurveEditor> ed (dynamic_cast<CurveEditor*> (p.createEditor()));
    ed->getCurve().setSelected (2);
    for (int k = 0; k < 400; ++k)
    {
        for (int i = 0; i < block; ++i)
        {
            const float w = rnd.nextFloat() * 2.f - 1.f;
            b0 = 0.99765f * b0 + w * 0.0990460f; b1 = 0.96300f * b1 + w * 0.2965164f; b2 = 0.57000f * b2 + w * 1.0526913f;
            const float pink = 0.2f * (b0 + b1 + b2 + w * 0.1848f);
            buf.setSample (0, i, pink); buf.setSample (1, i, pink);
        }
        p.processBlock (buf, midi);
        if (k % 8 == 0) ed->getCurve().updateNow();
    }
    auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.f);
    auto f = outDir.getChildFile ("curve-ui.png");
    f.deleteFile();
    juce::FileOutputStream os (f);
    juce::PNGImageFormat().writeImageToStream (img, os);
    check (os.getStatus().wasOk(), "Snapshot written: " + f.getFullPathName());
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::File outDir (argc > 1 ? juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]) : juce::File::getCurrentWorkingDirectory());
    outDir.createDirectory();

    CurveProcessor p;
    p.setPlayConfigDetails (2, 2, fs, block);
    responseTests (p);
    nullAndBypass (p);
    placementTests (p);
    modulationTest (p);
    if (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr || juce::SystemStats::getEnvironmentVariable ("DISPLAY", "").isNotEmpty())
        snapshot (p, outDir);

    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL TESTS PASSED" : "SOME TESTS FAILED", failures);
    return failures == 0 ? 0 : 1;
}
