#include "CleanEngine.h"

#include <algorithm>
#include <cmath>
#include <complex>

extern "C" {
#include "rnnoise.h"
}

namespace kc
{

namespace
{
    // RNNoise gain points (eband5ms * 200 Hz, referenced to 48 kHz)
    constexpr int ebandUnits[CleanEngine::numBands] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14,
                                                        16, 20, 24, 28, 34, 40, 48, 60, 78, 100 };
    inline double bandFreq (int i) { return ebandUnits[i] * 200.0; }

    constexpr double pi = 3.14159265358979323846;
    constexpr float minDb = -60.0f, maxDb = 6.0f;

    struct Design { double g, k, m0, m1, m2; };

    // log10 approximation, |error| < 1e-4 (=> < 0.001 dB), used only in the solver refinement
    inline float fastLog10 (float x) noexcept
    {
        int e; const float m = std::frexp (x, &e);              // x = m * 2^e, m in [0.5, 1)
        const float t = (m - 0.70710678f) / (m + 0.70710678f);  // atanh series around sqrt(1/2)
        const float t2 = t * t;
        const float ln = 2.0f * t * (1.0f + t2 * (0.33333333f + t2 * (0.2f + t2 * 0.14285714f)));
        return (ln + ((float) e - 0.5f) * 0.69314718f) * 0.43429448f;
    }

    Design design (int kind, double freq, double q, double fs, double gainDb)
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double t = std::tan (pi * freq / fs);
        Design d {};
        if (kind == 0)        // low shelf
        {
            d.g = t / std::sqrt (A); d.k = 1.0 / q;
            d.m0 = 1.0; d.m1 = d.k * (A - 1.0); d.m2 = A * A - 1.0;
        }
        else if (kind == 1)   // bell
        {
            d.g = t; d.k = 1.0 / (q * A);
            d.m0 = 1.0; d.m1 = d.k * (A * A - 1.0); d.m2 = 0.0;
        }
        else                  // high shelf
        {
            d.g = t * std::sqrt (A); d.k = 1.0 / q;
            d.m0 = A * A; d.m1 = d.k * (1.0 - A) * A; d.m2 = 1.0 - A * A;
        }
        return d;
    }

    // Exact response of the trapezoidal SVF (= bilinear transform of the prototype)
    double designResponseDb (const Design& d, double fs, double f)
    {
        const std::complex<double> s (0.0, std::tan (pi * std::min (f, 0.4999 * fs) / fs) / d.g);
        const auto D = s * s + d.k * s + 1.0;
        const auto H = d.m0 + (d.m1 * s + d.m2) / D;
        return 20.0 * std::log10 (std::max (1e-12, std::abs (H)));
    }
}

void CleanEngine::LP2::setup (double f, double q, double sr)
{
    const double w = 2.0 * pi * f / sr, al = std::sin (w) / (2.0 * q), cw = std::cos (w), a0 = 1.0 + al;
    b0 = (float) ((1.0 - cw) * 0.5 / a0); b1 = (float) ((1.0 - cw) / a0); b2 = b0;
    a1 = (float) (-2.0 * cw / a0); a2 = (float) ((1.0 - al) / a0);
}

CleanEngine::CleanEngine()  = default;
CleanEngine::~CleanEngine()
{
    if (rnn != nullptr) rnnoise_destroy (rnn);
}

void CleanEngine::prepare (double sampleRate, int maxChannels)
{
    fs = sampleRate;
    maxCh = std::max (1, maxChannels);
    states.assign ((size_t) maxCh, {});

    if (rnn != nullptr) rnnoise_destroy (rnn);
    rnn = rnnoise_create (nullptr);

    designFilters();
    buildSolver();

    mAtk = (float) (1.0 - std::exp (-subBlock / (0.005 * fs)));   // 5 ms open
    mRel = (float) (1.0 - std::exp (-subBlock / (0.040 * fs)));   // 40 ms close

    auto coef = [this] (double ms) { return (float) (1.0 - std::exp (-1.0 / (0.001 * ms * fs))); };
    atkFast = coef (0.3); relFast = coef (8.0);
    riseBg  = coef (200.0); fallBg = coef (60.0);
    holdSamples = (int) (0.015 * fs);
    openDecay = (float) std::exp (-1.0 / (0.025 * fs));

    // side-chain anti-alias low-pass (4th order Butterworth @ 20 kHz) when fs > 48 kHz
    needAA = fs > 50000.0;
    if (needAA) { aa1.setup (20000.0, 0.5412, fs); aa2.setup (20000.0, 1.3066, fs); }
    reset();
}

void CleanEngine::reset()
{
    for (auto& ch : states)
        for (auto& s : ch) s = {};
    curDb.fill (0.0f); mTgt.fill (1.0f); mCur.fill (1.0f);
    bandGains.fill (1.0f);
    scFill = 0; scPhase = 0.0; scPrev = 0.0f;
    envFast = envBg = 0.0f; openState = openCur = 0.0f; holdLeft = 0;
    aa1.z1 = aa1.z2 = aa2.z1 = aa2.z2 = 0.0f;
    subPos = 0;
    amountCur = amountTarget;
    for (int b = 0; b < numBands; ++b) coeffs[(size_t) b] = makeCoeffs (defs[(size_t) b], fs, 0.0);
    for (auto& m : meterBandDb) m.store (0.0f);
}

void CleanEngine::designFilters()
{
    // measured EverClean depth at 100 % (black-box, 09.12.2026), interpolated in log-frequency
    static const double df[] = { 50, 150, 300, 600, 4000, 8000, 20000 };
    static const double dd[] = { 30, 28,  16,   9,    9,   13,    14 };
    for (int i = 0; i < numBands; ++i)
    {
        const double f = std::max (50.0, bandFreq (i));
        int k = 0; while (k < 5 && f > df[k + 1]) ++k;
        const double t = std::clamp (std::log (f / df[k]) / std::log (df[k + 1] / df[k]), 0.0, 1.0);
        depthDb[(size_t) i] = (float) (dd[k] + t * (dd[k + 1] - dd[k]));
    }

    const double nyqLimit = 0.45 * fs;
    for (int i = 0; i < numBands; ++i)
    {
        auto& d = defs[(size_t) i];
        if (i == 0)
        {
            d = { Kind::lowShelf, 110.0, 0.6 };
        }
        else if (i == numBands - 1)
        {
            d = { Kind::highShelf, std::min (17500.0, 0.42 * fs), 0.6 };
        }
        else
        {
            const double f  = bandFreq (i);
            const double bw = 0.5 * (bandFreq (i + 1) - bandFreq (i - 1));
            d = { Kind::bell, std::min (f, nyqLimit), std::clamp (f / bw, 0.5, 2.0) };
        }
    }
}

CleanEngine::Coeffs CleanEngine::makeCoeffs (const FilterDef& d, double sampleRate, double gainDb)
{
    const int kind = d.kind == Kind::lowShelf ? 0 : (d.kind == Kind::bell ? 1 : 2);
    const auto x = design (kind, d.freq, d.q, sampleRate, gainDb);
    Coeffs c;
    const double a1 = 1.0 / (1.0 + x.g * (x.g + x.k));
    c.a1 = (float) a1;
    c.a2 = (float) (x.g * a1);
    c.a3 = (float) (x.g * x.g * a1);
    c.m0 = (float) x.m0; c.m1 = (float) x.m1; c.m2 = (float) x.m2;
    return c;
}

double CleanEngine::responseDb (const FilterDef& d, double sampleRate, double gainDb, double f)
{
    const int kind = d.kind == Kind::lowShelf ? 0 : (d.kind == Kind::bell ? 1 : 2);
    return designResponseDb (design (kind, d.freq, d.q, sampleRate, gainDb), sampleRate, f);
}

void CleanEngine::buildSolver()
{
    const double fLo = 40.0, fHi = std::min (20000.0, 0.45 * fs);
    for (int p = 0; p < gridPoints; ++p)
    {
        const double f = fLo * std::pow (fHi / fLo, p / double (gridPoints - 1));
        gridFreq[(size_t) p] = f;
        gridTan[(size_t) p] = std::tan (pi * std::min (f, 0.4999 * fs) / fs);
        int i = 0;
        while (i < numBands - 2 && bandFreq (i + 1) <= f) ++i;
        gridIdx[(size_t) p]  = i;
        gridFrac[(size_t) p] = (float) std::clamp ((f - bandFreq (i)) / (bandFreq (i + 1) - bandFreq (i)), 0.0, 1.0);
    }

    // R[p][j]: response in dB of filter j at grid p, per dB of gain (linearised at a -12 dB cut)
    const double ref = -12.0;
    std::vector<double> R ((size_t) gridPoints * numBands);
    for (int p = 0; p < gridPoints; ++p)
        for (int j = 0; j < numBands; ++j)
            R[(size_t) (p * numBands + j)] = responseDb (defs[(size_t) j], fs, ref, gridFreq[(size_t) p]) / ref;

    // Weight: log-spaced grid already gives perceptual weighting.
    // Normal equations with ridge regularisation: (R^T R + lambda I) X = R^T
    const int n = numBands;
    std::vector<double> A ((size_t) n * n, 0.0), B ((size_t) n * gridPoints, 0.0);
    for (int a = 0; a < n; ++a)
    {
        for (int b = 0; b < n; ++b)
        {
            double s = 0;
            for (int p = 0; p < gridPoints; ++p) s += R[(size_t) (p * n + a)] * R[(size_t) (p * n + b)];
            A[(size_t) (a * n + b)] = s;
        }
        for (int p = 0; p < gridPoints; ++p) B[(size_t) (a * gridPoints + p)] = R[(size_t) (p * n + a)];
    }
    double tr = 0; for (int a = 0; a < n; ++a) tr += A[(size_t) (a * n + a)];
    const double lambda = 1e-3 * tr / n;
    for (int a = 0; a < n; ++a) A[(size_t) (a * n + a)] += lambda;

    // Gauss-Jordan
    for (int c = 0; c < n; ++c)
    {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (std::abs (A[(size_t) (r * n + c)]) > std::abs (A[(size_t) (piv * n + c)])) piv = r;
        if (piv != c)
        {
            for (int k = 0; k < n; ++k) std::swap (A[(size_t) (c * n + k)], A[(size_t) (piv * n + k)]);
            for (int k = 0; k < gridPoints; ++k) std::swap (B[(size_t) (c * gridPoints + k)], B[(size_t) (piv * gridPoints + k)]);
        }
        const double inv = 1.0 / A[(size_t) (c * n + c)];
        for (int k = 0; k < n; ++k) A[(size_t) (c * n + k)] *= inv;
        for (int k = 0; k < gridPoints; ++k) B[(size_t) (c * gridPoints + k)] *= inv;
        for (int r = 0; r < n; ++r)
        {
            if (r == c) continue;
            const double f = A[(size_t) (r * n + c)];
            if (f == 0.0) continue;
            for (int k = 0; k < n; ++k) A[(size_t) (r * n + k)] -= f * A[(size_t) (c * n + k)];
            for (int k = 0; k < gridPoints; ++k) B[(size_t) (r * gridPoints + k)] -= f * B[(size_t) (c * gridPoints + k)];
        }
    }
    solver.assign ((size_t) n * gridPoints, 0.0f);
    for (size_t i = 0; i < solver.size(); ++i) solver[i] = (float) B[i];

    // linear map: band target dB (22) -> filter gain dB (22), through grid interpolation
    bandToFilter.assign ((size_t) n * n, 0.0f);
    for (int j = 0; j < n; ++j)
        for (int p = 0; p < gridPoints; ++p)
        {
            const int i = gridIdx[(size_t) p];
            const float fr = gridFrac[(size_t) p];
            const float s = solver[(size_t) (j * gridPoints + p)];
            bandToFilter[(size_t) (j * n + i)]     += s * (1.0f - fr);
            bandToFilter[(size_t) (j * n + i + 1)] += s * fr;
        }
}

// Map RNNoise band gains to an EverClean-like mask (unit amount):
// - depth depends only on frequency (measured: LF ~-30 dB, mids ~-9 dB, HF ~-14 dB at 100 %),
//   not on noise level (no knee),
// - per band "noise-ness" s in [0,1] from the network gain, smoothed across bands
//   (the original's mask is nearly broadband -> far fewer artefacts).
void CleanEngine::bandMaskDb (const float* g, float* outDb) const
{
    std::array<float, numBands> s {};
    float mean = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        const float gdb = 20.0f * std::log10 (std::max (g[b], 1e-6f));
        // network gain ~ Wiener-like in local SNR: g <= -7 dB (SNR < ~-5 dB) -> full depth,
        // g >= -0.3 dB (SNR > ~+13 dB) -> transparent
        float x = std::clamp ((-gdb - 0.3f) / 7.0f, 0.0f, 1.0f);
        x = x * x * (3.0f - 2.0f * x);                       // smoothstep
        s[(size_t) b] = x; mean += x;
    }
    mean /= (float) numBands;
    for (int b = 0; b < numBands; ++b)
    {
        const float sm = bandSmooth * mean + (1.0f - bandSmooth) * s[(size_t) b];
        outDb[b] = -depthDb[(size_t) b] * sm;
    }
}

void CleanEngine::computeFilterTargets (const float* g, float amount, float* outDb) const
{
    std::array<float, numBands> m {};
    bandMaskDb (g, m.data());
    std::array<float, gridPoints> t {};
    for (int p = 0; p < gridPoints; ++p)
    {
        const int i = gridIdx[(size_t) p];
        const float fr = gridFrac[(size_t) p];
        t[(size_t) p] = amount * ((1.0f - fr) * m[(size_t) i] + fr * m[(size_t) (i + 1)]);
    }
    for (int j = 0; j < numBands; ++j)
    {
        const float* row = solver.data() + (size_t) j * gridPoints;
        float s = 0.0f;
        for (int p = 0; p < gridPoints; ++p) s += row[p] * t[(size_t) p];
        outDb[j] = std::clamp (s, minDb, maxDb);
    }

    // Refinement: filters are not exactly dB-linear (bandwidth depends on gain),
    // so correct with the true cascade response a couple of times.
    for (int it = 0; it < refineIterations; ++it)
    {
        std::array<float, gridPoints> err {};
        realisedOnGrid (outDb, err.data());
        for (int p = 0; p < gridPoints; ++p) err[(size_t) p] = t[(size_t) p] - err[(size_t) p];
        for (int j = 0; j < numBands; ++j)
        {
            const float* row = solver.data() + (size_t) j * gridPoints;
            float s = 0.0f;
            for (int p = 0; p < gridPoints; ++p) s += row[p] * err[(size_t) p];
            outDb[j] = std::clamp (outDb[j] + s, minDb, maxDb);
        }
    }
}

void CleanEngine::realisedOnGrid (const float* filterDb, float* out) const
{
    for (int p = 0; p < gridPoints; ++p) out[p] = 0.0f;
    for (int j = 0; j < numBands; ++j)
    {
        const auto& d = defs[(size_t) j];
        const int kind = d.kind == Kind::lowShelf ? 0 : (d.kind == Kind::bell ? 1 : 2);
        const auto x = design (kind, d.freq, d.q, fs, filterDb[j]);
        const double invG = 1.0 / x.g;
        for (int p = 0; p < gridPoints; ++p)
        {
            // H = m0 + (m1 s + m2) / (s^2 + k s + 1), s = j w
            const double w  = gridTan[(size_t) p] * invG;
            const double dr = 1.0 - w * w, di = x.k * w;
            const double nr = x.m2, ni = x.m1 * w;
            const double den = dr * dr + di * di;
            const double qr = (nr * dr + ni * di) / den, qi = (ni * dr - nr * di) / den;
            const double hr = x.m0 + qr, hi = qi;
            out[p] += 10.0f * fastLog10 ((float) (hr * hr + hi * hi) + 1e-24f);
        }
    }
}

void CleanEngine::runSideChainFrame()
{
    const float vad = rnnoise_compute_gains (rnn, bandGains.data(), scBuf.data());

    // Speech presence per band, M in [0,1] (Clear/EverClean-like re-mix: out = voice + g * rest).
    // Broadband VAD dominates; band gains only add local detail. Lenient: band gain >= -3 dB -> speech.
    vadSm += 0.5f * (vad - vadSm);                                   // ~15 ms smoothing of the VAD
    const float v = std::clamp ((vadSm - vadLo) / (vadHi - vadLo), 0.0f, 1.0f);
    std::array<float, numBands> m {};
    float mean = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        const float gdb = 20.0f * std::log10 (std::max (bandGains[(size_t) b], 1e-6f));
        const float sb = bandWeight * std::clamp ((gdb + 9.0f) / 6.0f, 0.0f, 1.0f);
        m[(size_t) b] = std::max (v, sb);
        mean += m[(size_t) b];
    }
    mean /= (float) numBands;
    for (int b = 0; b < numBands; ++b)
        mTgt[(size_t) b] = std::max (v, bandSmooth * mean + (1.0f - bandSmooth) * m[(size_t) b]);

    float avg = 0.0f;
    const float af = amountCurve (amountCur);
    for (int b = 0; b < numBands; ++b)
    {
        const float db = -af * depthDb[(size_t) b] * (1.0f - mCur[(size_t) b]);
        meterBandDb[(size_t) b].store (db, std::memory_order_relaxed);
        avg += db;
    }
    meterAvgDb.store (avg / numBands, std::memory_order_relaxed);
    meterVad.store (vad, std::memory_order_relaxed);
}

void CleanEngine::updateCoeffs() noexcept
{
    const float af = amountCurve (amountCur) * (1.0f - openCur);
    std::array<float, numBands> unit {};
    for (int b = 0; b < numBands; ++b) unit[(size_t) b] = -depthDb[(size_t) b] * (1.0f - mCur[(size_t) b]);
    for (int j = 0; j < numBands; ++j)
    {
        const float* w = bandToFilter.data() + (size_t) j * numBands;
        float s = 0.0f;
        for (int b = 0; b < numBands; ++b) s += w[b] * unit[(size_t) b];
        curDb[(size_t) j] = s;
        coeffs[(size_t) j] = makeCoeffs (defs[(size_t) j], fs, std::clamp (af * s, minDb, maxDb));
    }
}

void CleanEngine::process (float* const* ch, int numCh, int numSamples, int scCh) noexcept
{
    numCh = std::min (numCh, maxCh);
    if (numCh <= 0 || rnn == nullptr) return;
    scCh = (scCh <= 0 || scCh > numCh) ? numCh : scCh;

    const float invCh = 1.0f / (float) scCh;
    const double outPerIn = 48000.0 / fs;    // side-chain samples per input sample
    int pos = 0;

    while (pos < numSamples)
    {
        if (subPos == 0 || forceUpdate)
        {
            forceUpdate = false;
            bool dirty = false;
            // amount smoothing (~20 ms)
            const float da = amountTarget - amountCur;
            if (std::abs (da) > 1e-5f) { amountCur += da * 0.5f * std::min (1.0f, subBlock / (float) (0.01 * fs)); dirty = true; }
            else if (da != 0.0f)       { amountCur = amountTarget; dirty = true; }

            if (openState != openCur) { openCur = openState; dirty = true; }

            for (int b = 0; b < numBands; ++b)
            {
                const float d = mTgt[(size_t) b] - mCur[(size_t) b];
                if (std::abs (d) > 1e-4f)
                {
                    mCur[(size_t) b] += (d > 0.0f ? mAtk : mRel) * d;   // open fast, close slowly
                    dirty = true;
                }
            }
            if (dirty) updateCoeffs();
        }

        int n = std::min (subBlock - subPos, numSamples - pos);

        // ---- side chain (mono, resampled to 48 kHz by linear interpolation)
        for (int i = scConsumed; i < n; ++i)
        {
            float m = 0.0f;
            for (int c = 0; c < scCh; ++c) m += ch[c][pos + i];
            m *= invCh;

            // ---- onset protection (zero latency): open the filters instantly on a sudden
            // rise above the background, hold until the network has seen the event.
            {
                const float a = std::abs (m);
                envFast += (a > envFast ? atkFast : relFast) * (a - envFast);
                envBg   += (envFast > envBg ? riseBg : fallBg) * (envFast - envBg);
                if (onsetProtect && envFast > 1e-3f && envFast > envBg * onsetRatio)
                {
                    const bool fresh = openState < 0.5f;
                    openState = 1.0f; holdLeft = holdSamples;
                    if (fresh)
                    {
                        // split here so this very sample is already processed open
                        splitAt = i;
                    }
                }
                else if (holdLeft > 0) --holdLeft;
                else openState *= openDecay;
                if (openState < 1e-3f) openState = 0.0f;
            }

            if (needAA) { m = aa1.tick (m); m = aa2.tick (m); }
            m *= 32768.0f;

            // emit side-chain samples located in (prev, cur]
            scPhase += outPerIn;
            while (scPhase >= 1.0)
            {
                scPhase -= 1.0;
                const float frac = (float) (1.0 - scPhase / outPerIn); // position between prev and cur
                scBuf[(size_t) scFill++] = scPrev + (m - scPrev) * std::clamp (frac, 0.0f, 1.0f);
                if (scFill == frameSize) { runSideChainFrame(); scFill = 0; }
            }
            scPrev = m;
            if (splitAt >= 0) break;
        }

        if (splitAt >= 0)
        {
            // samples [0, splitAt) use the old coefficients; sample splitAt has been
            // consumed by the side chain already and starts the next chunk.
            n = splitAt;
            scConsumed = 1;
            splitAt = -1;
            forceUpdate = true;
            if (n == 0) continue;
        }
        else
        {
            scConsumed = 0;
        }

        // ---- audio path: SVF cascade, zero latency
        for (int c = 0; c < numCh; ++c)
        {
            float* x = ch[c] + pos;
            auto& st = states[(size_t) c];
            for (int b = 0; b < numBands; ++b)
            {
                const auto& k = coeffs[(size_t) b];
                if (k.m1 == 0.0f && k.m2 == 0.0f && k.m0 == 1.0f)
                {
                    // identity: keep state consistent (filter of input) but output unchanged
                    float ic1 = st[(size_t) b].ic1, ic2 = st[(size_t) b].ic2;
                    for (int i = 0; i < n; ++i)
                    {
                        const float v0 = x[i];
                        const float v3 = v0 - ic2;
                        const float v1 = k.a1 * ic1 + k.a2 * v3;
                        const float v2 = ic2 + k.a2 * ic1 + k.a3 * v3;
                        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
                    }
                    st[(size_t) b].ic1 = ic1; st[(size_t) b].ic2 = ic2;
                    continue;
                }
                float ic1 = st[(size_t) b].ic1, ic2 = st[(size_t) b].ic2;
                for (int i = 0; i < n; ++i)
                {
                    const float v0 = x[i];
                    const float v3 = v0 - ic2;
                    const float v1 = k.a1 * ic1 + k.a2 * v3;
                    const float v2 = ic2 + k.a2 * ic1 + k.a3 * v3;
                    ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
                    x[i] = k.m0 * v0 + k.m1 * v1 + k.m2 * v2;
                }
                st[(size_t) b].ic1 = ic1; st[(size_t) b].ic2 = ic2;
            }
        }

        pos += n;
        subPos = (subPos + n) % subBlock;
    }
}

void CleanEngine::debugTargetAndRealised (const float* g, float amount,
                                          std::vector<double>& freqs,
                                          std::vector<double>& targetDb,
                                          std::vector<double>& realisedDb)
{
    std::array<float, numBands> w {};
    computeFilterTargets (g, amount, w.data());
    freqs.assign (gridFreq.begin(), gridFreq.end());
    targetDb.assign (gridPoints, 0.0);
    realisedDb.assign (gridPoints, 0.0);
    for (int p = 0; p < gridPoints; ++p)
    {
        const int i = gridIdx[(size_t) p];
        const float fr = gridFrac[(size_t) p];
        std::array<float, numBands> m {};
        bandMaskDb (g, m.data());
        targetDb[(size_t) p] = amount * ((1.0f - fr) * m[(size_t) i] + fr * m[(size_t) (i + 1)]);
        double s = 0;
        for (int j = 0; j < numBands; ++j)
            s += responseDb (defs[(size_t) j], fs, std::clamp (w[(size_t) j], minDb, maxDb), gridFreq[(size_t) p]);
        realisedDb[(size_t) p] = s;
    }
}

double CleanEngine::realisedDbAt (const float* g, float amount, double f)
{
    std::array<float, numBands> w {};
    computeFilterTargets (g, amount, w.data());
    double s = 0;
    for (int j = 0; j < numBands; ++j)
        s += responseDb (defs[(size_t) j], fs, std::clamp (amount * 0.0f + w[(size_t) j], minDb, maxDb), f);
    return s;
}

} // namespace kc
