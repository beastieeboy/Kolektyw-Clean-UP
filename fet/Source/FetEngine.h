// Kolektyw FET – DSP kompresora FET w stylu klasycznego 1176 (bez JUCE, testowalny offline).
// Pracuje na próbkach w częstotliwości nadpróbkowanej (fs = 2x host).
#pragma once
#include <cmath>
#include <algorithm>

namespace fet
{
inline float dbToLin (float db) { return std::pow (10.0f, db * 0.05f); }
inline float linToDb (float x)  { return 20.0f * std::log10 (std::max (x, 1.0e-9f)); }

enum Ratio { R4 = 0, R8, R12, R20, RAll };

struct Settings
{
    float inputDb = 0.f, outputDb = 0.f;
    float attack = 3.f;   // gałka 1..7 (7 = najszybciej, jak w oryginale)
    float release = 5.f;  // gałka 1..7 (7 = najszybciej)
    int ratio = R4;
    float mix = 1.f;      // 0..1
    bool scHpf = false;
    bool link = true;
};

// Czas ataku: 1 -> 800 us, 7 -> 20 us (log)
inline float attackSeconds (float knob)
{
    float t = (std::clamp (knob, 1.f, 7.f) - 1.f) / 6.f;
    return 800e-6f * std::pow (20e-6f / 800e-6f, t);
}
// Czas powrotu: 1 -> 1100 ms, 7 -> 50 ms (log)
inline float releaseSeconds (float knob)
{
    float t = (std::clamp (knob, 1.f, 7.f) - 1.f) / 6.f;
    return 1.1f * std::pow (0.05f / 1.1f, t);
}

struct RatioShape { float ratio, threshDb, kneeDb; };
inline RatioShape ratioShape (int r)
{
    switch (r)
    {
        case R8:   return { 8.f,  -14.f, 6.f };
        case R12:  return { 12.f, -16.f, 4.f };
        case R20:  return { 20.f, -18.f, 3.f };
        case RAll: return { 30.f, -20.f, 10.f };
        default:   return { 4.f,  -12.f, 8.f };
    }
}

// Statyczna krzywa: ile dB tłumienia dla poziomu detektora (dBFS)
inline float gainComputer (float levelDb, int ratio)
{
    const auto s = ratioShape (ratio);
    const float over = levelDb - s.threshDb;
    const float slope = 1.f - 1.f / s.ratio;
    float gr;
    if (over <= -0.5f * s.kneeDb)      gr = 0.f;
    else if (over >= 0.5f * s.kneeDb)  gr = slope * over;
    else { float d = over + 0.5f * s.kneeDb; gr = slope * d * d / (2.f * s.kneeDb); }

    if (ratio == RAll)
    {
        // „wszystkie przyciski”: krzywa przegina się – przy bardzo głośnym sygnale tłumienie lekko spada
        if (over > 12.f) gr -= 0.25f * (over - 12.f);
        gr = std::max (gr, 0.f);
    }
    return gr;
}

class Channel
{
public:
    void reset() { env = 0.f; hold = 0.f; hpZ = hpX = 0.f; dcX = dcY = 0.f; }
    float hpX = 0.f, hpZ = 0.f, dcX = 0.f, dcY = 0.f;
    float env = 0.f, hold = 0.f;

    // filtr detektora 1. rzędu (HPF ~100 Hz)
    float scFilter (float x, float a)
    {
        float y = a * (hpZ + x - hpX);
        hpX = x; hpZ = y;
        return y;
    }
    float dcBlock (float x, float r)
    {
        float y = x - dcX + r * dcY;
        dcX = x; dcY = y;
        return y;
    }
};

class Engine
{
public:
    void prepare (double sampleRateOversampled)
    {
        fs = (float) sampleRateOversampled;
        const float rc = 1.f / (2.f * 3.14159265f * 100.f);
        hpA = rc / (rc + 1.f / fs);
        dcR = std::exp (-2.f * 3.14159265f * 8.f / fs);
        holdCoef = std::exp (-1.f / (0.8f * fs));
        for (auto& c : ch) c.reset();
        grMeter = 0.f;
    }

    void setSettings (const Settings& s)
    {
        set = s;
        const float atk = attackSeconds (s.attack) * (s.ratio == RAll ? 0.6f : 1.f);
        attCoef = std::exp (-1.f / (atk * fs));
        relSec = releaseSeconds (s.release) * (s.ratio == RAll ? 0.8f : 1.f);
    }

    // in/out: dwa kanały (dla mono oba wskaźniki na ten sam bufor, nch = 1)
    // inGain/outGain podawane per próbka (wygładzone), liniowo
    void processSample (float* x, int nch, float inGain, float outGain)
    {
        float dry[2] = { x[0], nch > 1 ? x[1] : 0.f };
        float v[2], lvl[2];
        for (int c = 0; c < nch; ++c)
        {
            v[c] = x[c] * inGain;
            float d = set.scHpf ? ch[c].scFilter (v[c], hpA) : v[c];
            lvl[c] = std::abs (d);
        }
        if (set.link && nch > 1) lvl[0] = lvl[1] = std::max (lvl[0], lvl[1]);

        float maxGr = 0.f;
        for (int c = 0; c < nch; ++c)
        {
            auto& st = ch[c];
            // bezpiecznik: przy linku oba kanały mają ten sam detektor, więc env identyczne
            const float target = gainComputer (linToDb (lvl[c]), set.ratio);
            if (target > st.env)
                st.env = target + attCoef * (st.env - target);
            else
            {
                // powrót zależny od programu: im dłużej trwała kompresja, tym wolniej wraca (2 etapy)
                const float t = relSec * (1.f + 1.5f * st.hold);
                const float rc = std::exp (-1.f / (t * fs));
                st.env = target + rc * (st.env - target);
            }
            const float on = target > 2.f ? 1.f : 0.f;
            st.hold = on + holdCoef * (st.hold - on);
            maxGr = std::max (maxGr, st.env);

            float y = v[c] * dbToLin (-st.env);

            // FET: 2. harmoniczna rośnie z głębokością kompresji (zależna od poziomu przed tłumieniem)
            const float grAmt = std::min (st.env, 20.f) / 20.f;
            const float k2 = 0.03f * grAmt + 0.004f + (set.ratio == RAll ? 0.05f * grAmt : 0.f);
            y = y + k2 * y * std::tanh (v[c]);
            // stopień wyjściowy klasy A + transformator: miękkie, lekko asymetryczne nasycenie
            const float drive = 0.9f, bias = 0.08f;
            y = (std::tanh (drive * (y + bias)) - std::tanh (drive * bias)) / (drive * (1.f - std::pow (std::tanh (drive * bias), 2.f)));
            y = st.dcBlock (y, dcR);

            y *= outGain;
            x[c] = set.mix * y + (1.f - set.mix) * dry[c] * outGain;
        }
        grMeter = std::max (grMeter, maxGr);
    }

    // odczyt i zerowanie szczytu GR (dla UI)
    float takeGrPeak() { float g = grMeter; grMeter = 0.f; return g; }

    Settings set;
private:
    float fs = 96000.f, hpA = 0.99f, dcR = 0.999f, holdCoef = 0.9999f;
    float attCoef = 0.f, relSec = 0.2f;
    float grMeter = 0.f;
    Channel ch[2];
};
} // namespace fet
