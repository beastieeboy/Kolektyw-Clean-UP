// Offline tests for the Kolektyw Clean engine (no JUCE dependency).
// Usage: EngineTests [outDir]
#include "../Source/CleanEngine.h"
#include "kc_dfn.h"

#include <algorithm>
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


#ifndef KC_HAVE_DFN
 #define KC_HAVE_DFN 0
#endif

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    const std::string outDir = argc > 1 ? argv[1] : ".";
    const int fs = 48000;


    // 0) Raw network diagnostics: lsnr and mean mask over time
    {
        KcDfn* d = kc_dfn_create();
        std::printf ("dfn create: %s, hop %d, bands %d\n", d ? "ok" : "NULL", d ? (int) kc_dfn_hop (d) : 0, d ? (int) kc_dfn_num_bands (d) : 0);
        if (! d) { char err[4000]; kc_dfn_last_error (err, sizeof (err)); std::printf ("dfn error: %s\n", err); }
        if (d)
        {
            const char* names[] = { "pink -30", "voice -20 + pink -30", "white -40", "silence" };
            Buf pink = makePink (fs, 6.0, 11); scaleTo (pink, -30);
            Buf vo = makeVoice (fs, 6.0, 12); scaleTo (vo, -20);
            std::mt19937 rng (13); std::normal_distribution<float> nd;
            for (int k = 0; k < 4; ++k)
            {
                Buf x (pink.size(), 0.0f);
                for (size_t i = 0; i < x.size(); ++i)
                    x[i] = k == 0 ? pink[i] : k == 1 ? pink[i] + vo[i] : k == 2 ? 0.01f * nd (rng) : 0.0f;
                std::printf ("  %-22s", names[k]);
                float g[32];
                for (int fr = 0; fr * 480 + 480 <= (int) x.size(); ++fr)
                {
                    const float l = kc_dfn_process (d, x.data() + fr * 480, g);
                    if (fr % 100 == 99) { float m = 0; for (float v : g) m += v; std::printf (" [%ds lsnr %.0f m %.2f keep %.3f]", (fr + 1) / 100, l, m / 32, kc_dfn_keep (d)); }
                }
                std::printf ("\n");
            }
            kc_dfn_destroy (d);
        }
    }


    // 0b) Stock libDF enhancement on voice + pink noise (reference that the model works at all)
    {
        Buf pink = makePink (fs, 8.0, 21); scaleTo (pink, -30);
        Buf vo = makeVoice (fs, 8.0, 22); scaleTo (vo, -20);
        Buf x (pink.size()), y (pink.size(), 0.0f), yn (pink.size(), 0.0f);
        for (size_t i = 0; i < x.size(); ++i) x[i] = pink[i] + vo[i];
        const int r1 = kc_dfn_selftest (x.data(), y.data(), x.size());
        const int r2 = kc_dfn_selftest (pink.data(), yn.data(), pink.size());
        std::printf ("selftest rc %d/%d: mix in %.1f out %.1f dB | noise-only in %.1f out %.1f dB\n", r1, r2,
                     rmsDb (x, 4 * fs, x.size()), rmsDb (y, 4 * fs, y.size()), rmsDb (pink, 4 * fs, pink.size()), rmsDb (yn, 4 * fs, yn.size()));
    }

    // 1) ERB layout must match libDF (32 bands, 481 bins)
    {
        int w[kc::CleanEngine::numBands]; kc::CleanEngine::erbBandWidths (w);
        int sum = 0; bool minOk = true;
        for (int b = 0; b < kc::CleanEngine::numBands; ++b) { sum += w[b]; minOk &= w[b] >= 2; }
        std::printf ("ERB widths:"); for (int b = 0; b < kc::CleanEngine::numBands; ++b) std::printf (" %d", w[b]); std::printf ("\n");
        check (sum == 481 && minOk, "ERB layout covers 481 bins, min 2 bins/band");
    }

    // 2) Null at amount 0 (bit-exact)
    {
        kc::CleanEngine e; e.setAmount (0.0f); e.prepare (fs, 1, false);
        Buf x = makePink (fs, 3.0, 1); scaleTo (x, -18); Buf y = x;
        float* ch[1] = { y.data() };
        for (size_t p = 0; p < y.size(); p += 256) { float* c[1] = { y.data() + p }; e.process (c, 1, (int) std::min<size_t> (256, y.size() - p)); }
        (void) ch;
        double maxd = 0; for (size_t i = 0; i < x.size(); ++i) maxd = std::max (maxd, (double) std::fabs (x[i] - y[i]));
        check (maxd == 0.0, "amount 0 -> bit-exact passthrough");
    }

    // 3) Zero latency: impulse peak stays at sample 0 position (with reduction active on noise first)
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.prepare (fs, 1, false);
        Buf x (fs * 2, 0.0f); const size_t pos = fs + 1234; x[pos] = 1.0f;
        for (size_t p = 0; p < x.size(); p += 128) { float* c[1] = { x.data() + p }; e.process (c, 1, 128); }
        size_t pk = 0; for (size_t i = 0; i < x.size(); ++i) if (std::fabs (x[i]) > std::fabs (x[pk])) pk = i;
        std::printf ("impulse peak at %+d samples\n", (int) pk - (int) pos);
        check (pk == pos, "zero latency (impulse peak not delayed)");
    }

    // 4) No overshoot around a tone burst over noise
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.prepare (fs, 1, false);
        Buf x = makePink (fs, 6.0, 2); scaleTo (x, -40);
        for (size_t i = 2 * fs; i < 4 * (size_t) fs; ++i) x[i] += (float) (0.3 * std::sin (2 * PI * 1000.0 * i / fs));
        float inPk = 0; for (auto v : x) inPk = std::max (inPk, std::fabs (v));
        for (size_t p = 0; p < x.size(); p += 128) { float* c[1] = { x.data() + p }; e.process (c, 1, 128); }
        float outPk = 0; for (auto v : x) outPk = std::max (outPk, std::fabs (v));
        std::printf ("burst peak in %.3f out %.3f\n", inPk, outPk);
        check (outPk <= 1.12f * inPk, "no overshoot on tone burst");
    }

    // 4b) FFT mode: zero latency, no overshoot, null at amount 0
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.setFftMode (true); e.prepare (fs, 1, false);
        Buf x = makePink (fs, 6.0, 3); scaleTo (x, -40);
        for (size_t i = 2 * fs; i < 4 * (size_t) fs; ++i) x[i] += (float) (0.3 * std::sin (2 * PI * 440.0 * i / fs));
        const size_t pos = 5 * fs + 77; x[pos] += 0.9f;
        float inPk = 0; for (auto v : x) inPk = std::max (inPk, std::fabs (v));
        Buf y = x;
        for (size_t p = 0; p < y.size(); p += 128) { float* c[1] = { y.data() + p }; e.process (c, 1, (int) std::min<size_t> (128, y.size() - p)); }
        float outPk = 0; bool finite = true; for (auto v : y) { outPk = std::max (outPk, std::fabs (v)); finite &= std::isfinite (v); }
        size_t pk = pos - 200; for (size_t i = pos - 200; i < pos + 200; ++i) if (std::fabs (y[i]) > std::fabs (y[pk])) pk = i;
        std::printf ("FFT mode: peak in %.3f out %.3f, impulse at %+d\n", inPk, outPk, (int) pk - (int) pos);
        check (finite && outPk <= 1.12f * inPk, "FFT mode: finite, no overshoot");
        check (pk == pos, "FFT mode: zero latency");
        kc::CleanEngine z; z.setAmount (0.0f); z.setFftMode (true); z.prepare (fs, 1, false);
        Buf w = x; for (size_t p = 0; p < w.size(); p += 256) { float* c[1] = { w.data() + p }; z.process (c, 1, (int) std::min<size_t> (256, w.size() - p)); }
        double md = 0; for (size_t i = 0; i < x.size(); ++i) md = std::max (md, (double) std::fabs (x[i] - w[i]));
        check (md == 0.0, "FFT mode: amount 0 -> bit-exact passthrough");
        // toggling during playback stays finite
        kc::CleanEngine tg; tg.setAmount (0.7f); tg.prepare (fs, 1, false);
        Buf v = x; bool fin = true;
        for (size_t p = 0, n = 0; p < v.size(); p += 128, ++n) { if (n % 200 == 0) tg.setFftMode ((n / 200) % 2 == 1); float* c[1] = { v.data() + p }; tg.process (c, 1, (int) std::min<size_t> (128, v.size() - p)); }
        for (auto q : v) fin &= std::isfinite (q);
        check (fin, "FFT toggle during playback: finite output");
    }

    // 4c) Release knob extremes: finite, no overshoot, zero latency kept
    for (float rel : { 0.0f, 1.0f })
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.setFftMode (true); e.setRelease (rel); e.prepare (fs, 1, false);
        Buf x = makePink (fs, 4.0, 5); scaleTo (x, -40);
        for (size_t i = fs; i < 3 * (size_t) fs; ++i) x[i] += (float) (0.3 * std::sin (2 * PI * 330.0 * i / fs));
        float inPk = 0; for (auto v : x) inPk = std::max (inPk, std::fabs (v));
        for (size_t p = 0; p < x.size(); p += 128) { float* c[1] = { x.data() + p }; e.process (c, 1, (int) std::min<size_t> (128, x.size() - p)); }
        float outPk = 0; bool fin = true; for (auto v : x) { outPk = std::max (outPk, std::fabs (v)); fin &= std::isfinite (v); }
        std::printf ("release %.0f: peak in %.3f out %.3f\n", rel * 100, inPk, outPk);
        check (fin && outPk <= 1.12f * inPk, rel == 0.0f ? "release fast: finite, no overshoot" : "release soft: finite, no overshoot");
    }

    // 4d) 2.13 styles (Gladki, Spokojny): finite, no overshoot, zero latency, amount 0 bit-exact, switching safe
    for (int st : { 1, 2 })
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.setStyle (st); e.prepare (fs, 1, false);
        Buf x = makePink (fs, 6.0, 9); scaleTo (x, -40);
        for (size_t i = 2 * fs; i < 4 * (size_t) fs; ++i) x[i] += (float) (0.3 * std::sin (2 * PI * 440.0 * i / fs));
        const size_t pos = 5 * fs + 77; x[pos] += 0.9f;
        float inPk = 0; for (auto v : x) inPk = std::max (inPk, std::fabs (v));
        Buf y = x;
        for (size_t p = 0; p < y.size(); p += 128) { float* c[1] = { y.data() + p }; e.process (c, 1, (int) std::min<size_t> (128, y.size() - p)); }
        float outPk = 0; bool fin = true; for (auto v : y) { outPk = std::max (outPk, std::fabs (v)); fin &= std::isfinite (v); }
        size_t pk = pos - 200; for (size_t i = pos - 200; i < pos + 200; ++i) if (std::fabs (y[i]) > std::fabs (y[pk])) pk = i;
        std::printf ("style %d: peak in %.3f out %.3f, impulse at %+d\n", st, inPk, outPk, (int) pk - (int) pos);
        check (fin && outPk <= 1.12f * inPk, "style: finite, no overshoot");
        check (pk == pos, "style: zero latency");
        kc::CleanEngine z; z.setAmount (0.0f); z.setStyle (st); z.prepare (fs, 1, false);
        Buf w = x; for (size_t p = 0; p < w.size(); p += 256) { float* c[1] = { w.data() + p }; z.process (c, 1, (int) std::min<size_t> (256, w.size() - p)); }
        double md = 0; for (size_t i = 0; i < x.size(); ++i) md = std::max (md, (double) std::fabs (x[i] - w[i]));
        check (md == 0.0, "style: amount 0 -> bit-exact passthrough");
    }
    {
        kc::CleanEngine tg; tg.setAmount (0.8f); tg.prepare (fs, 2, false);
        Buf l = makePink (fs, 6.0, 12); scaleTo (l, -30); Buf r = makePink (fs, 6.0, 13); scaleTo (r, -30); bool fin = true;
        for (size_t p = 0, n = 0; p < l.size(); p += 128, ++n) { if (n % 150 == 0) tg.setStyle ((int) (n / 150) % 3); float* c[2] = { l.data() + p, r.data() + p }; tg.process (c, 2, (int) std::min<size_t> (128, l.size() - p)); }
        for (auto q : l) fin &= std::isfinite (q);
        check (fin, "style switching during playback: finite output");
    }

    // 5) Mapping accuracy: smooth random masks and single open bands (vocal harmonics)
    {
        kc::CleanEngine e; e.lowKeepHz = 0.0f; e.prepare (fs, 1, false);   // mapping accuracy measured without the 2.15 low-end keep
        std::printf ("FIR length %d taps\n", e.firLength());
        std::mt19937 rng (7); std::uniform_real_distribution<float> u (0, 1);
        for (float amt : { 1.0f, 0.5f, 0.25f })
        {
            double acc = 0; int cnt = 0; double maxOver = -99;
            for (int trial = 0; trial < 40; ++trial)
            {
                float g[kc::CleanEngine::numBands]; float v = u (rng);
                for (int b = 0; b < kc::CleanEngine::numBands; ++b) { v = std::clamp (v + 0.35f * (u (rng) - 0.5f), 0.0f, 1.0f); g[b] = v; }
                std::vector<double> f, t, r; e.debugTargetAndRealised (g, amt, f, t, r);
                for (size_t i = 0; i < f.size(); ++i) if (f[i] > 40 && f[i] < 18000) { acc += (t[i] - r[i]) * (t[i] - r[i]); ++cnt; maxOver = std::max (maxOver, r[i]); }
            }
            const double rms = std::sqrt (acc / cnt);
            std::printf ("mapping rms error @amount %.2f: %.2f dB, max realised %+.2f dB\n", amt, rms, maxOver);
            check (rms < 2.0, "smooth masks: FIR error < 2 dB rms");
            check (maxOver < 0.5, "smooth masks: no boost above 0 dB");
        }
        for (int pb : { 2, 6, 10, 16, 22 })
        {
            float g[kc::CleanEngine::numBands]; for (int b = 0; b < kc::CleanEngine::numBands; ++b) g[b] = b == pb ? 1.0f : 0.0f;
            std::vector<double> f, t, r; e.debugTargetAndRealised (g, 1.0f, f, t, r);
            size_t im = 0; for (size_t i = 0; i < f.size(); ++i) if (t[i] > t[im]) im = i;
            const double best = r[im], tmax = t[im];
            std::printf ("single open band %d @ -40 dB floor: realised at peak %+.1f dB (target %+.1f) @ %.0f Hz\n", pb, best, tmax, f[im]);
            check (best > -6.0 || tmax < -1.0, "single open band passes (> -6 dB)");
        }
    }

    // 6) Noise reduction + voice preservation (meaningful only with the real model)
    {
        const double secs = 12.0;
        Buf voice = makeVoice (fs, secs, 3); scaleTo (voice, -20);
        Buf noise = makePink (fs, secs, 4); scaleTo (noise, -30);
        for (float amt : { 0.3f, 0.6f, 1.0f })
        {
            kc::CleanEngine en, ev; en.lowKeepHz = ev.lowKeepHz = 0.0f;   // pink noise: 1/3 of its energy sits below 200 Hz
            en.setAmount (amt); en.prepare (fs, 1, false); ev.setAmount (amt); ev.prepare (fs, 1, false);
            // drive both engines with the mixture, apply the same gains to components via linearity:
            // process mixture, noise-only and voice-only through three engines fed identical side chains is not possible,
            // so measure noise-only reduction and mixture-vs-input voice band level.
            Buf n2 = noise, mix (voice.size());
            for (size_t i = 0; i < mix.size(); ++i) mix[i] = voice[i] + noise[i];
            Buf mixIn = mix;
            for (size_t p = 0; p < n2.size(); p += 128) { float* c[1] = { n2.data() + p }; en.process (c, 1, 128); }
            for (size_t p = 0; p < mix.size(); p += 128) { float* c[1] = { mix.data() + p }; ev.process (c, 1, 128); }
            const size_t a = 4 * fs, b = voice.size();
            const double nr = rmsDb (noise, a, b) - rmsDb (n2, a, b);
            const double mixLoss = rmsDb (mixIn, a, b) - rmsDb (mix, a, b);
            std::printf ("amount %.0f%% (limit %.0f dB): noise-only reduction %.1f dB, voice+noise level change %.2f dB\n",
                         amt * 100, (amt * kc::CleanEngine::maxAttenDb), nr, -mixLoss);
            if (KC_HAVE_DFN && amt == 1.0f) check (nr >= 0.5 * (amt * kc::CleanEngine::maxAttenDb) * 0.5, "real model: pink noise reduced");
            if (amt == 1.0f) { std::vector<const Buf*> w { &mixIn, &mix }; writeWav (outDir + "/voice_noise_in_out.wav", w, fs); }
        }
    }

    // 7) CPU: stereo 30 s, inline network
    {
        kc::CleanEngine e; e.setAmount (0.8f); e.prepare (fs, 2, false);
        Buf l = makePink (fs, 30.0, 5), r = makePink (fs, 30.0, 6); scaleTo (l, -38); scaleTo (r, -38);   // FIR active
        auto t0 = std::chrono::steady_clock::now();
        for (size_t p = 0; p < l.size(); p += 128) { float* c[2] = { l.data() + p, r.data() + p }; e.process (c, 2, 128); }
        const double sec = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("CPU: %.2f %% of one core (stereo 48k/128, network inline, model=%d)\n", 100.0 * sec / 30.0, (int) KC_HAVE_DFN);
        check (sec / 30.0 < 0.25, "CPU < 25 % of one core");
    }


    // 8) Anti-phase background (L = -R) must be reduced like any background
    {
        kc::CleanEngine e; e.setAmount (1.0f); e.lowKeepHz = 0.0f; e.prepare (fs, 2, false);
        Buf l = makePink (fs, 6.0, 31); scaleTo (l, -30); Buf r = l; for (auto& v : r) v = -v;
        Buf li = l;
        for (size_t p = 0; p < l.size(); p += 128) { float* c[2] = { l.data() + p, r.data() + p }; e.process (c, 2, 128); }
        const double red = rmsDb (li, 2 * fs, li.size()) - rmsDb (l, 2 * fs, l.size());
        std::printf ("anti-phase noise reduction @100%%: %.1f dB\n", red);
        check (red > 0.8 * kc::CleanEngine::maxAttenDb, "anti-phase background reduced");
    }

    // 8a) 2.15 low-end keep: nothing below 120 Hz is cut, the band above still is
    {
        kc::CleanEngine e; e.prepare (fs, 1, false);
        float g[kc::CleanEngine::numBands]; for (auto& v : g) v = 0.0f;
        std::vector<double> f, t, r; e.debugTargetAndRealised (g, 1.0f, f, t, r);
        double worstLo = 0; for (size_t i = 0; i < f.size(); ++i) if (f[i] < 90) worstLo = std::min (worstLo, r[i]);
        double at1k = 0; for (size_t i = 0; i < f.size(); ++i) if (f[i] > 900 && f[i] < 1100) at1k = r[i];
        std::printf ("low keep: worst below 90 Hz %.1f dB, at 1 kHz %.1f dB\n", worstLo, at1k);
        check (worstLo > -3.0 && at1k < -15.0, "low end below 120 Hz left alone, mids still cut");
    }

    // 8b) Lookahead: at amount 0 the output is the input delayed by exactly the reported latency
    {
        kc::CleanEngine e; e.setAmount (0.0f); e.setLookaheadMs (2); e.prepare (fs, 1, false);
        const int d = e.latencySamples();
        Buf x = makePink (fs, 1.0, 77); Buf y = x;
        for (size_t p = 0; p < y.size(); p += 100) { float* c[1] = { y.data() + p }; e.process (c, 1, (int) std::min<size_t> (100, y.size() - p)); }
        double err = 0; for (size_t i = (size_t) d; i < x.size(); ++i) err = std::max (err, (double) std::abs (y[i] - x[i - (size_t) d]));
        std::printf ("lookahead 2 ms: latency %d samples, max err %.3g\n", d, err);
        check (d == (int) std::lround (0.002 * fs) && err < 1e-6, "lookahead delays audio by the reported latency");
    }

    // 8c) 2.15 side-chain 3/4: analysis only. The audio path must not contain the reference,
    //     a silent bus = no reference, a live bus = reference used.
    {
        Buf x = makePink (fs, 2.0, 91), r = makePink (fs, 2.0, 92), z (x.size(), 0.0f);
        auto run = [&] (const Buf& ref, bool useRef, bool& active)
        {
            kc::CleanEngine e; e.setAmount (0.8f); e.prepare (fs, 1, false);
            Buf y = x; active = false;
            for (size_t p = 0; p < y.size(); p += 256)
            {
                const int n = (int) std::min<size_t> (256, y.size() - p);
                float* c[1] = { y.data() + p }; const float* rr[1] = { ref.data() + p };
                e.process (c, 1, n, -1, useRef ? rr : nullptr, useRef ? 1 : 0);
                active = active || e.meterRefActive.load();
            }
            std::printf ("side chain: model has ref %d, ", (int) e.modelHasRef());
            return y;
        };
        bool a0 = false, a1 = false, a2 = false;
        Buf y0 = run (z, false, a0);
        Buf y1 = run (z, true, a1);
        Buf y2 = run (r, true, a2);
        double d01 = 0, fin = 0;
        for (size_t i = 0; i < x.size(); ++i) { d01 = std::max (d01, (double) std::abs (y0[i] - y1[i])); if (! std::isfinite (y2[i])) fin = 1; }
        // the reference must never leak into the output: output energy stays at/below the input
        double ex = 0, ey = 0; for (size_t i = 0; i < x.size(); ++i) { ex += x[i] * x[i]; ey += y2[i] * y2[i]; }
        std::printf ("no bus vs silent bus max diff %.3g, silent active %d, live active %d, out/in %.1f dB\n",
                     d01, (int) a1, (int) a2, 10 * std::log10 ((ey + 1e-20) / (ex + 1e-20)));
        check (d01 < 1e-6 && ! a1 && a2 && fin == 0 && ey <= ex * 1.01, "side chain 3/4: silent bus = no bus, live bus used, never in the audio");
    }

    std::printf ("%s (%d failures)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
