// Testy offline Kolektyw FET: krzywa statyczna, czasy, THD, mix, bezpieczeństwo, zrzut UI.
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cstdio>

static int fails = 0;
static void check (bool ok, const char* what) { std::printf ("  [%s] %s\n", ok ? " OK " : "FAIL", what); if (! ok) ++fails; }

static double goertzel (const float* x, int n, double f, double sr)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * f / sr, c = 2.0 * std::cos (w);
    double s1 = 0, s2 = 0;
    for (int i = 0; i < n; ++i) { double s = x[i] + c * s1 - s2; s2 = s1; s1 = s; }
    return std::sqrt (s1 * s1 + s2 * s2 - c * s1 * s2) * 2.0 / n;
}

struct Rig
{
    FetProcessor p;
    double sr = 48000; int bs = 512;
    Rig() { p.setPlayConfigDetails (2, 2, sr, bs); p.prepareToPlay (sr, bs); }
    void set (const char* id, float v) { auto* q = p.apvts.getParameter (id); q->setValueNotifyingHost (q->convertTo0to1 (v)); }
    // przepuszcza sygnał, zwraca wyjście kanału 0
    std::vector<float> run (const std::vector<float>& in)
    {
        std::vector<float> out (in.size());
        juce::AudioBuffer<float> b (2, bs); juce::MidiBuffer m;
        for (size_t pos = 0; pos < in.size(); pos += (size_t) bs)
        {
            const int n = (int) std::min ((size_t) bs, in.size() - pos);
            b.setSize (2, n, false, false, true);
            for (int c = 0; c < 2; ++c) std::copy (in.begin() + (long) pos, in.begin() + (long) pos + n, b.getWritePointer (c));
            p.processBlock (b, m);
            std::copy (b.getReadPointer (0), b.getReadPointer (0) + n, out.begin() + (long) pos);
        }
        return out;
    }
};

static std::vector<float> sine (double f, float db, double sr, int n)
{
    std::vector<float> v ((size_t) n); const float a = std::pow (10.f, db / 20.f);
    for (int i = 0; i < n; ++i) v[(size_t) i] = a * (float) std::sin (2 * juce::MathConstants<double>::pi * f * i / sr);
    return v;
}
static float tailDb (const std::vector<float>& v, double f, double sr)
{
    const int n = (int) sr / 2; return (float) juce::Decibels::gainToDecibels (goertzel (v.data() + v.size() - (size_t) n, n, f, sr));
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    const juce::String outDir = argc > 1 ? argv[1] : ".";
    const double sr = 48000;

    std::printf ("1) Krzywa statyczna (1 kHz, Input 0 dB, atak 3, release 5): GR w dB\n   in dBFS:");
    const float lv[] = { -40, -24, -18, -12, -6, 0 };
    for (float l : lv) std::printf ("%7.0f", l);
    std::printf ("\n");
    const char* names[] = { "4", "8", "12", "20", "All" };
    float gr0[5][6];
    for (int r = 0; r < 5; ++r)
    {
        std::printf ("   %-6s :", names[r]);
        for (int k = 0; k < 6; ++k)
        {
            Rig g; g.set (pid::ratio, (float) r);
            auto o = g.run (sine (1000, lv[k], sr, (int) sr * 2));
            gr0[r][k] = lv[k] - tailDb (o, 1000, sr);
            std::printf ("%7.1f", gr0[r][k]);
        }
        std::printf ("\n");
    }
    check (std::abs (gr0[0][0]) < 0.3f, "-40 dBFS: brak kompresji (|zmiana| < 0.3 dB)");
    check (gr0[0][5] > 6.f && gr0[3][5] > gr0[0][5], "0 dBFS: GR rośnie z ratio (20 > 4)");
    check (gr0[1][4] > gr0[0][4], "8:1 mocniej niż 4:1 przy -6 dBFS");

    std::printf ("2) Gałka Input: -18 dBFS, 4:1\n");
    {
        float res[3]; float ins[] = { 0, 12, 24 };
        for (int k = 0; k < 3; ++k)
        {
            Rig g; g.set (pid::input, ins[k]);
            auto o = g.run (sine (1000, -18, sr, (int) sr * 2));
            res[k] = -18 + ins[k] - tailDb (o, 1000, sr);
            std::printf ("   Input %+5.0f dB -> GR %.1f dB\n", ins[k], res[k]);
        }
        check (res[2] > res[1] && res[1] > res[0], "więcej Input = więcej kompresji");
    }

    std::printf ("3) Czasy (engine 96 kHz, skok -40 -> -0 dBFS, 4:1)\n");
    for (float atk : { 1.f, 4.f, 7.f })
    {
        fet::Engine e; e.prepare (96000); fet::Settings s; s.attack = atk; s.release = 7; e.setSettings (s);
        // stan ustalony docelowy
        float final = 0;
        { fet::Engine f; f.prepare (96000); f.setSettings (s); for (int i = 0; i < 96000; ++i) { float x[2] = { 1.f, 1.f }; f.processSample (x, 2, 1, 1); } final = f.takeGrPeak(); }
        int i63 = -1;
        for (int i = 0; i < 9600 && i63 < 0; ++i)
        {
            float x[2] = { 1.f, 1.f }; e.processSample (x, 2, 1, 1);
            if (e.takeGrPeak() >= 0.632f * final) i63 = i;
        }
        std::printf ("   atak %.0f: 63%% GR po %.0f us (spec %.0f us)\n", atk, i63 / 96000.0 * 1e6, fet::attackSeconds (atk) * 1e6);
    }
    for (float rel : { 1.f, 4.f, 7.f })
    {
        fet::Engine e; e.prepare (96000); fet::Settings s; s.release = rel; e.setSettings (s);
        for (int i = 0; i < 9600; ++i) { float x[2] = { 1.f, 1.f }; e.processSample (x, 2, 1, 1); }  // 100 ms kompresji
        const float g0 = e.takeGrPeak(); int i37 = -1;
        for (int i = 0; i < 96000 * 4 && i37 < 0; ++i)
        {
            float x[2] = { 0.f, 0.f }; e.processSample (x, 2, 1, 1);
            if (e.takeGrPeak() <= 0.368f * g0) i37 = i;
        }
        std::printf ("   release %.0f: powrót do 37%% po %.0f ms (spec %.0f ms)\n", rel, i37 / 96.0, fet::releaseSeconds (rel) * 1e3);
    }

    std::printf ("4) Zniekształcenia (100 Hz)\n");
    auto thd = [&] (float lvl, float input, int ratio) {
        Rig g; g.set (pid::input, input); g.set (pid::ratio, (float) ratio);
        auto o = g.run (sine (100, lvl, sr, (int) sr * 2));
        const int n = (int) sr; const float* t = o.data() + o.size() - (size_t) n;
        double f1 = goertzel (t, n, 100, sr), h = 0;
        for (int k = 2; k <= 6; ++k) h += std::pow (goertzel (t, n, 100.0 * k, sr), 2);
        return (float) (100.0 * std::sqrt (h) / f1);
    };
    const float tClean = thd (-30, 0, 0), tGr = thd (-12, 18, 0), tAll = thd (-12, 18, 4);
    std::printf ("   bez kompresji -30 dBFS: THD %.3f %%\n   4:1, ~10+ dB GR: THD %.3f %%\n   ALL, ten sam poziom: THD %.3f %%\n", tClean, tGr, tAll);
    check (tClean < 0.2f, "czysto bez kompresji (THD < 0.2 %)");
    check (tGr > tClean && tAll > tGr, "zniekształcenia rosną z kompresją i w trybie ALL");

    std::printf ("5) Mix 0 %% = sygnał suchy\n");
    {
        Rig g; g.set (pid::mix, 0); g.set (pid::input, 24);
        auto o = g.run (sine (1000, -6, sr, (int) sr));
        const float d = tailDb (o, 1000, sr) + 6;
        std::printf ("   zmiana poziomu: %.3f dB, latencja %d próbek\n", d, g.p.getLatencySamples());
        check (std::abs (d) < 0.05f, "mix 0: poziom = wejście (±0.05 dB)");
    }

    std::printf ("6) Bezpieczeństwo: szum +6 dBFS, Input +40, ALL, atak 7\n");
    {
        Rig g; g.set (pid::input, 40); g.set (pid::ratio, 4); g.set (pid::attack, 7); g.set (pid::release, 7);
        juce::Random rnd (1); std::vector<float> v ((size_t) sr * 2);
        for (auto& x : v) x = 2.f * (rnd.nextFloat() * 2 - 1);
        auto o = g.run (v); float pk = 0; bool finite = true;
        for (float x : o) { finite &= std::isfinite (x); pk = std::max (pk, std::abs (x)); }
        std::printf ("   szczyt wyjścia: %.2f dBFS\n", juce::Decibels::gainToDecibels (pk));
        check (finite, "brak NaN/Inf");
        check (pk < 4.f, "wyjście ograniczone");
    }

    std::printf ("7) Zrzut UI\n");
    {
        FetProcessor p; p.setPlayConfigDetails (2, 2, sr, 512); p.prepareToPlay (sr, 512);
        p.grDb.store (7.f);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        for (int i = 0; i < 40; ++i) dynamic_cast<FetEditor*> (ed.get())->timerCallback();
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::File f (outDir + "/kolektyw-fet-ui.png"); f.deleteFile();
        juce::FileOutputStream os (f); juce::PNGImageFormat().writeImageToStream (img, os);
        std::printf ("   zapisano %s\n", f.getFullPathName().toRawUTF8());
    }

    std::printf ("\nWYNIK: %s (%d błędów)\n", fails == 0 ? "wszystko OK" : "SĄ BŁĘDY", fails);
    return fails == 0 ? 0 : 1;
}
