// Offline tests for the Kolektyw Clean engine (no JUCE dependency).
// Usage: EngineTests [outDir]
#include "../Source/CleanEngine.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using Buf = std::vector<float>;
static constexpr double PI = 3.14159265358979323846;
static int failures = 0;

static void check (bool ok, const char* what)
{
    std::printf ("[%s] %s\n", ok ? " OK " : "FAIL", what);
    if (! ok) ++failures;
}

static double rmsDb (const Buf& x, size_t a, size_t b)
{
    double s = 0; for (size_t i = a; i < b; ++i) s += (double) x[i] * x[i];
    return 10.0 * std::log10 (s / double (b - a) + 1e-30);
}

static void writeWav (const std::string& path, const std::vector<const Buf*>& chans, int fs)
{
    const uint32_t n = (uint32_t) chans[0]->size(), nc = (uint32_t) chans.size();
    std::ofstream f (path, std::ios::binary);
    auto w32 = [&] (uint32_t v) { f.write ((const char*) &v, 4); };
    auto w16 = [&] (uint16_t v) { f.write ((const char*) &v, 2); };
    f.write ("RIFF", 4); w32 (36 + n * nc * 4); f.write ("WAVEfmt ", 8);
    w32 (16); w16 (3); w16 ((uint16_t) nc); w32 ((uint32_t) fs); w32 ((uint32_t) fs * nc * 4); w16 ((uint16_t) (nc * 4)); w16 (32);
    f.write ("data", 4); w32 (n * nc * 4);
    for (uint32_t i = 0; i < n; ++i) for (auto* c : chans) f.write ((const char*) &(*c)[i], 4);
}

// Simple biquad band-pass (RBJ, constant 0 dB peak) for formants
struct BP { double b0, b2, a1, a2, z1 = 0, z2 = 0;
    BP (double f, double q, double fs) { double w = 2 * PI * f / fs, al = std::sin (w) / (2 * q), a0 = 1 + al;
        b0 = al / a0; b2 = -al / a0; a1 = -2 * std::cos (w) / a0; a2 = (1 - al) / a0; }
    double tick (double x) { double y = b0 * x + z1; z1 = -a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };

// Synthetic "voice": glottal pulse train with vibrato through 3 formants, syllable envelope
static Buf makeVoice (int fs, double seconds, unsigned seed)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> u (0, 1);
    const size_t n = (size_t) (fs * seconds);
    Buf out (n);
    BP f1 (700, 6, fs), f2 (1200, 8, fs), f3 (2600, 10, fs), f4 (3500, 10, fs);
    double ph = 0, f0 = 140;
    size_t sylStart = 0, sylLen = (size_t) (0.25 * fs), gapLen = (size_t) (0.12 * fs);
    for (size_t i = 0; i < n; ++i)
    {
        size_t t = i - sylStart;
        if (t >= sylLen + gapLen) { sylStart = i; t = 0; sylLen = (size_t) ((0.15 + 0.25 * u (rng)) * fs); gapLen = (size_t) ((0.06 + 0.2 * u (rng)) * fs); f0 = 110 + 120 * u (rng); }
        double env = 0;
        if (t < sylLen) { double x = (double) t / sylLen; env = std::sin (PI * x); env = std::pow (env, 0.6); }
        double f = f0 * (1 + 0.02 * std::sin (2 * PI * 5.5 * i / fs));
        ph += f / fs; double g = 0; if (ph >= 1) { ph -= 1; g = 1; }
        double src = g - 0.0; // impulse train
        double v = 2.0 * f1.tick (src) + 1.2 * f2.tick (src) + 0.6 * f3.tick (src) + 0.3 * f4.tick (src);
        out[i] = (float) (env * v * 3.0);
    }
    return out;
}

static Buf makePink (int fs, double seconds, unsigned seed)
{
    std::mt19937 rng (seed); std::normal_distribution<double> nd;
    const size_t n = (size_t) (fs * seconds); Buf out (n);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (size_t i = 0; i < n; ++i)
    {
        double w = nd (rng);
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        out[i] = (float) ((b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362) * 0.11); b6 = w * 0.115926;
    }
    return out;
}

static void scaleTo (Buf& x, double dbfsRms)
{
    double cur = rmsDb (x, 0, x.size()); double g = std::pow (10.0, (dbfsRms - cur) / 20.0);
    for (auto& v : x) v = (float) (v * g);
}

int main (int argc, char** argv)
{
    const std::string outDir = argc > 1 ? argv[1] : ".";

    // ---------- 1. Null test at amount = 0
    {
        const int fs = 48000; auto x = makePink (fs, 3.0, 1); auto ref = x;
        kc::CleanEngine e; e.prepare (fs, 1); e.setAmount (0.0f); e.reset();
        float* p[] = { x.data() };
        for (size_t i = 0; i < x.size(); i += 256) { float* q[] = { x.data() + i }; e.process (q, 1, (int) std::min<size_t> (256, x.size() - i)); }
        double maxd = 0; for (size_t i = 0; i < x.size(); ++i) maxd = std::max (maxd, (double) std::abs (x[i] - ref[i]));
        std::printf ("    null: max |diff| = %g\n", maxd);
        check (maxd == 0.0, "Amount 0 % = bit-exact passthrough");
        (void) p;
    }

    // ---------- 2. Latency: impulse on noise background at 100 %
    {
        const int fs = 48000;
        kc::CleanEngine e; e.prepare (fs, 1); e.setAmount (1.0f); e.reset();
        auto bg = makePink (fs, 2.0, 7); scaleTo (bg, -50);
        Buf x = bg; const size_t at = (size_t) (1.5 * fs); x[at] += 0.9f;
        Buf y = x;
        for (size_t i = 0; i < y.size(); i += 64) { float* q[] = { y.data() + i }; e.process (q, 1, (int) std::min<size_t> (64, y.size() - i)); }
        size_t pk = at - 10; for (size_t i = at - 10; i < at + 200; ++i) if (std::abs (y[i]) > std::abs (y[pk])) pk = i;
        std::printf ("    impulse at %zu, output peak at %zu (offset %d samples), peak %.3f\n", at, pk, (int) pk - (int) at, y[pk]);
        check (pk == at, "Zero latency: output peak at the same sample as input");
    }

    // ---------- 3. Noise reduction on synthetic voice + pink noise (shadow filtering)
    for (int fs : { 44100, 48000, 96000 })
    {
        const double secs = 12.0;
        auto voice = makeVoice (fs, secs, 3); scaleTo (voice, -24);
        auto noise = makePink (fs, secs, 4);  scaleTo (noise, -40);
        for (size_t i = 0; i < (size_t) fs; ++i) voice[i] = 0.0f;   // first second noise only
        Buf mix (voice.size()); for (size_t i = 0; i < mix.size(); ++i) mix[i] = voice[i] + noise[i];
        Buf ym = mix, yv = voice, yn = noise;

        kc::CleanEngine e; e.prepare (fs, 3); e.setAmount (1.0f); e.reset();
        const int block = 128;
        auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < mix.size(); i += block)
        {
            int n = (int) std::min<size_t> (block, mix.size() - i);
            float* q[] = { ym.data() + i, yv.data() + i, yn.data() + i };
            e.process (q, 3, n, 1);   // side chain from the mix only; clean & noise get identical filtering
        }
        auto t1 = std::chrono::steady_clock::now();

        const size_t a = (size_t) (1.5 * fs), b = mix.size();
        const double snrIn  = rmsDb (voice, a, b) - rmsDb (noise, a, b);
        const double snrOut = rmsDb (yv, a, b) - rmsDb (yn, a, b);
        const double voiceLoss = rmsDb (yv, a, b) - rmsDb (voice, a, b);
        const double noiseOnly = rmsDb (ym, (size_t) (0.5 * fs), (size_t) (0.95 * fs)) - rmsDb (mix, (size_t) (0.5 * fs), (size_t) (0.95 * fs));
        // CPU: 3 channels processed here, scale to stereo approx later; measure engine alone separately
        std::printf ("    fs=%d: SNR in %.1f dB -> out %.1f dB (+%.1f), voice level %.2f dB, noise-only segment %.1f dB\n",
                     fs, snrIn, snrOut, snrOut - snrIn, voiceLoss, noiseOnly);
        check (snrOut - snrIn > 2.0, "SNR (whole file incl. voiced parts) improves by > 2 dB");
        check (voiceLoss > -3.0, "Voice level drops less than 3 dB");
        check (noiseOnly < -8.0 && noiseOnly > -16.0, "Noise-only (pink) reduced 8..16 dB like EverClean (-11.5)");
        (void) t0; (void) t1;

        if (fs == 48000)
            writeWav (outDir + "/test_voice_noise_in_out_48k.wav", { &mix, &ym }, fs);
    }

    // ---------- 4. CPU: stereo 48 kHz, 128-sample blocks, 60 s of audio
    {
        const int fs = 48000; const double secs = 60.0;
        auto l = makePink (fs, secs, 11), r = makePink (fs, secs, 12);
        scaleTo (l, -30); scaleTo (r, -30);
        auto v = makeVoice (fs, secs, 13); scaleTo (v, -20);
        for (size_t i = 0; i < l.size(); ++i) { l[i] += v[i]; r[i] += v[i]; }
        kc::CleanEngine e; e.prepare (fs, 2); e.setAmount (0.8f); e.reset();
        auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i < l.size(); i += 128)
        {
            int n = (int) std::min<size_t> (128, l.size() - i);
            float* q[] = { l.data() + i, r.data() + i }; e.process (q, 2, n);
        }
        auto t1 = std::chrono::steady_clock::now();
        double sec = std::chrono::duration<double> (t1 - t0).count();
        std::printf ("    CPU: %.1f ms for %.0f s stereo => %.3f %% of one core (realtime x%.0f)\n",
                     sec * 1000, secs, 100.0 * sec / secs, secs / sec);
        check (sec / secs < 0.03, "CPU < 3 % of one core (stereo, 48 kHz, 128 buffer)");
    }

    // ---------- 5. Filter mapping accuracy (target vs realised curve)
    {
        kc::CleanEngine e; e.prepare (48000, 1);
        std::mt19937 rng (5); std::uniform_real_distribution<float> u (0.02f, 1.0f);
        double worst = 0, rmsSum = 0; int cnt = 0;
        FILE* csv = std::fopen ((outDir + "/mapping.csv").c_str(), "w");
        for (int trial = 0; trial < 50; ++trial)
        {
            float g[kc::CleanEngine::numBands];
            for (auto& x : g) x = u (rng);
            if (trial == 0) for (int i = 0; i < 22; ++i) g[i] = i > 4 && i < 12 ? 1.0f : 0.05f; // voice band open
            std::vector<double> f, t, r;
            e.debugTargetAndRealised (g, 1.0f, f, t, r);
            for (size_t p = 0; p < f.size(); ++p)
            {
                double d = r[p] - t[p];
                if (f[p] > 100 && f[p] < 16000) { worst = std::max (worst, std::abs (d)); rmsSum += d * d; ++cnt; }
                if (trial == 0 && csv) std::fprintf (csv, "%.1f,%.2f,%.2f\n", f[p], t[p], r[p]);
            }
        }
        if (csv) std::fclose (csv);
        std::printf ("    mapping error 100 Hz-16 kHz: rms %.2f dB, worst %.2f dB\n", std::sqrt (rmsSum / cnt), worst);
        check (std::sqrt (rmsSum / cnt) < 3.0, "Band curve realised within 3 dB rms");
    }

    std::printf ("\n%s (%d failures)\n", failures == 0 ? "ALL TESTS PASSED" : "SOME TESTS FAILED", failures);
    return failures == 0 ? 0 : 1;
}
