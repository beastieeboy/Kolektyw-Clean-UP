#include "CleanEngine.h"

#include <algorithm>
#include <chrono>
#include <complex>

#include "kc_dfn.h"

#if defined(__APPLE__)
 #include <pthread.h>
 #include <sys/qos.h>
#endif

namespace kc
{

namespace
{
    constexpr double pi = 3.14159265358979323846;
    constexpr float minDb = -60.0f, maxDb = 6.0f;

    struct Design { double g, k, m0, m1, m2; };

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

    double designResponseDb (const Design& d, double fs, double f)
    {
        const std::complex<double> s (0.0, std::tan (pi * std::min (f, 0.4999 * fs) / fs) / d.g);
        const auto D = s * s + d.k * s + 1.0;
        const auto H = d.m0 + (d.m1 * s + d.m2) / D;
        return 20.0 * std::log10 (std::max (1e-12, std::abs (H)));
    }

    inline float fastLog10 (float x) noexcept
    {
        int e; const float m = std::frexp (x, &e);
        const float t = (m - 0.70710678f) / (m + 0.70710678f);
        const float t2 = t * t;
        const float ln = 2.0f * t * (1.0f + t2 * (0.33333333f + t2 * (0.2f + t2 * 0.14285714f)));
        return (ln + ((float) e - 0.5f) * 0.69314718f) * 0.43429448f;
    }
}

// ---------------------------------------------------------------- ERB layout (same as libDF erb_fb)
void CleanEngine::erbBandWidths (int* out)
{
    const double sr = 48000.0, fft = 960.0, widthHz = sr / fft;
    auto freq2erb = [] (double f) { return 9.265 * std::log (1.0 + f / (24.7 * 9.265)); };
    auto erb2freq = [] (double n) { return 24.7 * 9.265 * (std::exp (n / 9.265) - 1.0); };
    const double lo = freq2erb (0.0), hi = freq2erb (sr / 2.0);
    const double step = (hi - lo) / numBands;
    int prev = 0, over = 0, sum = 0;
    for (int i = 1; i <= numBands; ++i)
    {
        const double f = erb2freq (lo + i * step);
        const int fb = (int) std::lround ((float) (f / widthHz));
        int nb = fb - prev - over;
        if (nb < 2) { over = 2 - nb; nb = 2; } else over = 0;
        out[i - 1] = nb; prev = fb; sum += nb;
    }
    out[numBands - 1] += 1; sum += 1;
    const int tooLarge = sum - (int) (fft / 2 + 1);
    if (tooLarge > 0) out[numBands - 1] -= tooLarge;
}

void CleanEngine::LP2::setup (double f, double q, double sr)
{
    const double w = 2.0 * pi * f / sr, al = std::sin (w) / (2.0 * q), cw = std::cos (w), a0 = 1.0 + al;
    b0 = (float) ((1.0 - cw) * 0.5 / a0); b1 = (float) ((1.0 - cw) / a0); b2 = b0;
    a1 = (float) (-2.0 * cw / a0); a2 = (float) ((1.0 - al) / a0);
}

CleanEngine::CleanEngine() = default;
CleanEngine::~CleanEngine() { release(); }

void CleanEngine::release()
{
    workerRun.store (false);
    if (worker.joinable()) worker.join();
    if (dfn != nullptr) { kc_dfn_destroy (dfn); dfn = nullptr; }
}

void CleanEngine::prepare (double sampleRate, int maxChannels, bool realtimeWorker)
{
    release();
    fs = sampleRate;
    maxCh = std::max (1, maxChannels);
    states.assign ((size_t) maxCh, {});

    dfn = kc_dfn_create();

    designFilters();
    buildSolver();

    openCoef  = (float) (1.0 - std::exp (-subBlock / (0.001 * openMs  * fs)));
    closeCoef = (float) (1.0 - std::exp (-subBlock / (0.001 * closeMs * fs)));

    needAA = fs > 50000.0;
    if (needAA) { aa1.setup (20000.0, 0.5412, fs); aa2.setup (20000.0, 1.3066, fs); }

    reset();

    useWorker = realtimeWorker && dfn != nullptr;
    if (useWorker)
    {
        workerRun.store (true);
        worker = std::thread ([this] { workerLoop(); });
    }
}

void CleanEngine::reset()
{
    for (auto& ch : states)
        for (auto& s : ch) s = {};
    curDb.fill (0.0f); tgtDb.fill (0.0f);
    lastGains.fill (1.0f);
    newTarget = false;
    amountUsed = -1.0f;
    scFill = 0; scPhase = 0.0; scPrev = 0.0f;
    subPos = 0;
    inWrite.store (0); inRead.store (0); outWrite.store (0); outRead.store (0);
    aa1.z1 = aa1.z2 = aa2.z1 = aa2.z2 = 0.0f;
    for (int b = 0; b < numBands; ++b) coeffs[(size_t) b] = makeCoeffs (defs[(size_t) b], fs, 0.0);
    for (auto& m : meterBandDb) m.store (0.0f);
}

void CleanEngine::designFilters()
{
    int w[numBands]; erbBandWidths (w);
    std::array<int, numBands + 1> start {};
    for (int i = 0; i < numBands; ++i) start[(size_t) i + 1] = start[(size_t) i] + w[i];
    const double hz = 50.0, nyqLimit = 0.45 * fs;

    for (int i = 0; i < numBands; ++i)
        bandCentre[(size_t) i] = (start[(size_t) i] + 0.5 * (w[i] - 1)) * hz;

    for (int i = 0; i < numBands; ++i)
    {
        auto& d = defs[(size_t) i];
        if (i == 0)
            d = { Kind::lowShelf, std::max (40.0, start[1] * hz), 0.7 };
        else if (i == numBands - 1)
            d = { Kind::highShelf, std::min (start[(size_t) i] * hz, 0.42 * fs), 0.7 };
        else
        {
            const double f  = bandCentre[(size_t) i];
            const double bw = w[i] * hz;
            d = { Kind::bell, std::min (f, nyqLimit), std::clamp (f / bw, 0.7, 2.5) };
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
        gridTan[(size_t) p]  = std::tan (pi * std::min (f, 0.4999 * fs) / fs);
        int i = 0;
        while (i < numBands - 2 && bandCentre[(size_t) i + 1] <= f) ++i;
        gridIdx[(size_t) p]  = i;
        gridFrac[(size_t) p] = (float) std::clamp ((f - bandCentre[(size_t) i]) / (bandCentre[(size_t) i + 1] - bandCentre[(size_t) i]), 0.0, 1.0);
    }

    const double ref = -12.0;
    const int n = numBands;
    std::vector<double> R ((size_t) gridPoints * n);
    for (int p = 0; p < gridPoints; ++p)
        for (int j = 0; j < n; ++j)
            R[(size_t) (p * n + j)] = responseDb (defs[(size_t) j], fs, ref, gridFreq[(size_t) p]) / ref;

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
    const double lambda = 2e-3 * tr / n;
    for (int a = 0; a < n; ++a) A[(size_t) (a * n + a)] += lambda;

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
}

// ---------------------------------------------------------------- mask -> filter gains
void CleanEngine::bandTargets (const float* g, float attenDb, float* bandDb) const
{
    // Re-mix like a separator: out = voice + lim * rest  ->  per band gain = lim + (1 - lim) * mask
    const float lim = std::pow (10.0f, -attenDb / 20.0f);
    for (int b = 0; b < numBands; ++b)
    {
        const float lin = lim + (1.0f - lim) * std::clamp (g[b], 0.0f, 1.0f);
        bandDb[b] = attenDb <= 0.0f ? 0.0f : 20.0f * std::log10 (std::max (lin, 1e-6f));
    }
}

void CleanEngine::gridTarget (const float* bandDb, float* t) const
{
    for (int p = 0; p < gridPoints; ++p)
    {
        const int i = gridIdx[(size_t) p];
        const float fr = gridFrac[(size_t) p];
        t[p] = (1.0f - fr) * bandDb[i] + fr * bandDb[i + 1];
    }
}

void CleanEngine::realisedOnGrid (const float* filterDb, float* out) const
{
    for (int p = 0; p < gridPoints; ++p) out[p] = 0.0f;
    for (int j = 0; j < numBands; ++j)
    {
        if (filterDb[j] == 0.0f) continue;
        const auto& d = defs[(size_t) j];
        const int kind = d.kind == Kind::lowShelf ? 0 : (d.kind == Kind::bell ? 1 : 2);
        const auto x = design (kind, d.freq, d.q, fs, filterDb[j]);
        const double invG = 1.0 / x.g;
        for (int p = 0; p < gridPoints; ++p)
        {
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

void CleanEngine::solveFilters (const float* bandDb, float* outDb) const
{
    bool allZero = true;
    for (int b = 0; b < numBands; ++b) if (bandDb[b] != 0.0f) { allZero = false; break; }
    if (allZero) { for (int j = 0; j < numBands; ++j) outDb[j] = 0.0f; return; }

    std::array<float, gridPoints> t {};
    gridTarget (bandDb, t.data());
    for (int j = 0; j < numBands; ++j)
    {
        const float* row = solver.data() + (size_t) j * gridPoints;
        float s = 0.0f;
        for (int p = 0; p < gridPoints; ++p) s += row[p] * t[(size_t) p];
        outDb[j] = std::clamp (s, minDb, maxDb);
    }
    for (int it = 0; it < 2; ++it)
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

// ---------------------------------------------------------------- side chain
float CleanEngine::computeGains (const float* frame, float* gains) noexcept
{
    if (dfn == nullptr) { for (int b = 0; b < numBands; ++b) gains[b] = 1.0f; return 40.0f; }
    return kc_dfn_process (dfn, frame, gains);
}

void CleanEngine::applyNewGains (const float* g, float lsnr) noexcept
{
    const float a = std::clamp (amountTarget, 0.0f, 1.0f);
    std::array<float, numBands> bandDb {}, filt {};
    bandTargets (g, amountToDb (a), bandDb.data());
    solveFilters (bandDb.data(), filt.data());
    tgtDb = filt;
    newTarget = true;
    amountUsed = a;

    float avg = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        lastGains[(size_t) b] = g[b];
        meterBandDb[(size_t) b].store (bandDb[(size_t) b], std::memory_order_relaxed);
        avg += bandDb[(size_t) b];
    }
    lastLsnr = lsnr;
    meterAvgDb.store (avg / numBands, std::memory_order_relaxed);
    meterVad.store (std::clamp ((lsnr + 5.0f) / 25.0f, 0.0f, 1.0f), std::memory_order_relaxed);
}

void CleanEngine::onFrameComplete() noexcept
{
    if (! useWorker)
    {
        std::array<float, numBands> g {};
        const float l = computeGains (scBuf.data(), g.data());
        applyNewGains (g.data(), l);
        return;
    }
    const unsigned w = inWrite.load (std::memory_order_relaxed);
    const unsigned r = inRead.load (std::memory_order_acquire);
    if (w - r >= (unsigned) queueSlots) { droppedFrames.fetch_add (1, std::memory_order_relaxed); return; }
    inQ[w % queueSlots] = scBuf;
    inWrite.store (w + 1, std::memory_order_release);
}

void CleanEngine::consumeResults() noexcept
{
    if (! useWorker) return;
    const unsigned r = outRead.load (std::memory_order_relaxed);
    const unsigned w = outWrite.load (std::memory_order_acquire);
    if (r == w) return;
    const auto res = outQ[(w - 1) % queueSlots];   // only the newest result matters
    outRead.store (w, std::memory_order_release);
    applyNewGains (res.g.data(), res.lsnr);
}

void CleanEngine::workerLoop()
{
#if defined(__APPLE__)
    pthread_set_qos_class_self_np (QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    while (workerRun.load (std::memory_order_relaxed))
    {
        const unsigned r = inRead.load (std::memory_order_relaxed);
        const unsigned w = inWrite.load (std::memory_order_acquire);
        if (r == w)
        {
            std::this_thread::sleep_for (std::chrono::microseconds (250));
            continue;
        }
        const auto frame = inQ[r % queueSlots];
        inRead.store (r + 1, std::memory_order_release);

        Result res;
        res.lsnr = computeGains (frame.data(), res.g.data());

        const unsigned ow = outWrite.load (std::memory_order_relaxed);
        outQ[ow % queueSlots] = res;
        outWrite.store (ow + 1, std::memory_order_release);
    }
}

void CleanEngine::updateCoeffs() noexcept
{
    for (int b = 0; b < numBands; ++b)
        coeffs[(size_t) b] = makeCoeffs (defs[(size_t) b], fs, std::clamp (curDb[(size_t) b], minDb, maxDb));
}

// ---------------------------------------------------------------- audio
void CleanEngine::process (float* const* ch, int numCh, int numSamples, int scCh) noexcept
{
    numCh = std::min (numCh, maxCh);
    if (numCh <= 0) return;
    scCh = (scCh <= 0 || scCh > numCh) ? numCh : scCh;

    const float invCh = 1.0f / (float) scCh;
    const double outPerIn = 48000.0 / fs;
    int pos = 0;

    while (pos < numSamples)
    {
        if (subPos == 0)
        {
            consumeResults();

            // amount changed (e.g. host bypass glide): re-solve from the last mask right away
            if (std::abs (amountTarget - amountUsed) > 0.02f || (amountTarget <= 0.0f && amountUsed > 0.0f))
                applyNewGains (lastGains.data(), lastLsnr);

            bool dirty = false;
            for (int b = 0; b < numBands; ++b)
            {
                const float d = tgtDb[(size_t) b] - curDb[(size_t) b];
                if (d == 0.0f) continue;
                if (std::abs (d) < 0.01f) curDb[(size_t) b] = tgtDb[(size_t) b];
                else curDb[(size_t) b] += (d > 0.0f ? openCoef : closeCoef) * d;
                dirty = true;
            }
            if (dirty) updateCoeffs();
        }

        const int n = std::min (subBlock - subPos, numSamples - pos);

        // ---- side chain (mono, resampled to 48 kHz by linear interpolation)
        for (int i = 0; i < n; ++i)
        {
            float m = 0.0f;
            for (int c = 0; c < scCh; ++c) m += ch[c][pos + i];
            m *= invCh;
            if (needAA) { m = aa1.tick (m); m = aa2.tick (m); }

            scPhase += outPerIn;
            while (scPhase >= 1.0)
            {
                scPhase -= 1.0;
                const float frac = (float) (1.0 - scPhase / outPerIn);
                scBuf[(size_t) scFill++] = scPrev + (m - scPrev) * std::clamp (frac, 0.0f, 1.0f);
                if (scFill == frameSize) { onFrameComplete(); scFill = 0; }
            }
            scPrev = m;
        }

        // ---- audio path: SVF cascade, zero latency
        for (int c = 0; c < numCh; ++c)
        {
            float* x = ch[c] + pos;
            auto& st = states[(size_t) c];
            for (int b = 0; b < numBands; ++b)
            {
                const auto& k = coeffs[(size_t) b];
                float ic1 = st[(size_t) b].ic1, ic2 = st[(size_t) b].ic2;
                if (k.m1 == 0.0f && k.m2 == 0.0f && k.m0 == 1.0f)
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const float v3 = x[i] - ic2;
                        const float v1 = k.a1 * ic1 + k.a2 * v3;
                        const float v2 = ic2 + k.a2 * ic1 + k.a3 * v3;
                        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
                    }
                }
                else
                {
                    for (int i = 0; i < n; ++i)
                    {
                        const float v0 = x[i];
                        const float v3 = v0 - ic2;
                        const float v1 = k.a1 * ic1 + k.a2 * v3;
                        const float v2 = ic2 + k.a2 * ic1 + k.a3 * v3;
                        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
                        x[i] = k.m0 * v0 + k.m1 * v1 + k.m2 * v2;
                    }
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
    std::array<float, numBands> bandDb {}, filt {};
    bandTargets (g, amountToDb (amount), bandDb.data());
    solveFilters (bandDb.data(), filt.data());
    std::array<float, gridPoints> t {};
    gridTarget (bandDb.data(), t.data());
    freqs.assign (gridFreq.begin(), gridFreq.end());
    targetDb.assign (t.begin(), t.end());
    realisedDb.assign (gridPoints, 0.0);
    for (int p = 0; p < gridPoints; ++p)
    {
        double s = 0;
        for (int j = 0; j < numBands; ++j)
            s += responseDb (defs[(size_t) j], fs, filt[(size_t) j], gridFreq[(size_t) p]);
        realisedDb[(size_t) p] = s;
    }
}

} // namespace kc
