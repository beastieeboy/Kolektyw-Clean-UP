#include "CleanEngine.h"
#if defined(__APPLE__)
 #include <dispatch/dispatch.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>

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

    typedef float v4 __attribute__ ((vector_size (16)));

    inline v4 load4 (const float* p) noexcept { v4 v; std::memcpy (&v, p, sizeof (v)); return v; }

    // n must be a multiple of 16
    inline float dot (const float* a, const float* b, int n) noexcept
    {
        v4 s0 = { 0, 0, 0, 0 }, s1 = s0, s2 = s0, s3 = s0;
        for (int i = 0; i < n; i += 16)
        {
            s0 += load4 (a + i)      * load4 (b + i);
            s1 += load4 (a + i + 4)  * load4 (b + i + 4);
            s2 += load4 (a + i + 8)  * load4 (b + i + 8);
            s3 += load4 (a + i + 12) * load4 (b + i + 12);
        }
        const v4 s = (s0 + s1) + (s2 + s3);
        return (s[0] + s[1]) + (s[2] + s[3]);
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
CleanEngine::~CleanEngine()
{
    release();
#if defined(__APPLE__)
    if (wakeSem != nullptr) { dispatch_release ((dispatch_semaphore_t) wakeSem); wakeSem = nullptr; }
#endif
}

void CleanEngine::release()
{
    workerRun.store (false);
#if defined(__APPLE__)
    if (wakeSem != nullptr) dispatch_semaphore_signal ((dispatch_semaphore_t) wakeSem);
#endif
    if (worker.joinable()) worker.join();
    if (dfn != nullptr) { kc_dfn_destroy (dfn); dfn = nullptr; }
}

void CleanEngine::prepare (double sampleRate, int maxChannels, bool realtimeWorker)
{
    release();
    fs = sampleRate;
    maxCh = std::max (1, maxChannels);

    firLen = std::clamp ((int) std::lround (1024.0 * fs / 48000.0 / 16.0) * 16, 256, maxFir);
    fadeLen = std::max (subBlock, (int) std::lround (0.001 * fadeMs * fs));
    fadeStep = (float) subBlock / (float) fadeLen;

    hFrom.assign ((size_t) firLen, 0.0f); hTo = hFrom; hNow = hFrom;
    hist.assign ((size_t) maxCh, std::vector<float> ((size_t) firLen * 2, 0.0f));
    clampEnv.assign ((size_t) maxCh, 0.0f); clampGain.assign ((size_t) maxCh, 1.0f);
    lookBuf.assign ((size_t) maxCh, std::vector<float> ((size_t) std::lround (maxLookMs * fs * 0.001) + 2, 0.0f));
    lookUsed = -1; lookLen = 0; lookPos = 0;
    agcPow = 0.01; refAgcPow = 0.0025; agcFresh = refAgcFresh = true;
    envRel  = (float) std::exp (-1.0 / (0.020 * fs));
    gainRel = (float) (1.0 - std::exp (-1.0 / (0.005 * fs)));
    dN = std::clamp (firLen * 4, 4096, designN);

    // FFT tables
    const int N = dN;
    dRe.assign ((size_t) N, 0.0f); dIm.assign ((size_t) N, 0.0f);
    twRe.resize ((size_t) N / 2); twIm.resize ((size_t) N / 2);
    for (int k = 0; k < N / 2; ++k) { twRe[(size_t) k] = (float) std::cos (2.0 * pi * k / N); twIm[(size_t) k] = (float) -std::sin (2.0 * pi * k / N); }
    bitrev.resize ((size_t) N);
    int bits = 0; while ((1 << bits) < N) ++bits;
    for (int i = 0; i < N; ++i) { int r = 0; for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b); bitrev[(size_t) i] = r; }

    // gentle taper over the last quarter of the truncated min-phase response
    taper.assign ((size_t) firLen, 1.0f);
    const int tl = firLen / 4;
    for (int i = 0; i < tl; ++i) taper[(size_t) (firLen - tl + i)] = (float) (0.5 + 0.5 * std::cos (pi * (i + 1) / (double) tl));

    int w[numBands]; erbBandWidths (w);
    int start = 0;
    for (int i = 0; i < numBands; ++i) { bandCentre[(size_t) i] = (start + 0.5 * (w[i] - 1)) * 50.0; start += w[i]; }

    const double frameMs = 1000.0 * frameSize / 48000.0;
    openK  = (float) (1.0 - std::exp (-frameMs / std::max (0.1f, openMs)));
    closeK = (float) (1.0 - std::exp (-frameMs / std::max (0.1f, closeMs)));
    closeVoiceK = (float) (1.0 - std::exp (-frameMs / std::max (0.1f, closeVoiceMs)));
    tailCloseK = (float) (1.0 - std::exp (-frameMs / std::max (0.1f, tailCloseMs)));
    holdFrames = std::max (0, (int) std::lround (holdMs / frameMs));

    dfn = kc_dfn_create();
    hasRef = dfn != nullptr && kc_dfn_has_ref (dfn) != 0;

    needAA = fs > 50000.0;
    if (needAA) { aa1.setup (20000.0, 0.5412, fs); aa2.setup (20000.0, 1.3066, fs); raa1 = aa1; raa2 = aa2; }

    reset();

    meterModelOk.store (dfn != nullptr ? 1 : 0);
    useWorker = realtimeWorker && dfn != nullptr;
    if (useWorker)
    {
#if defined(__APPLE__)
        if (wakeSem == nullptr) wakeSem = (void*) dispatch_semaphore_create (0);
#endif
        workerRun.store (true);
        worker = std::thread ([this] { workerLoop(); });
    }
}

void CleanEngine::reset()
{
    for (auto& h : hist) std::fill (h.begin(), h.end(), 0.0f);
    histPos = 0;
    std::fill (hFrom.begin(), hFrom.end(), 0.0f); hFrom[0] = 1.0f;
    hTo = hFrom; hNow = hFrom;
    identityTo = identityNow = true;
    fadePos = 1.0f;
    smDb.fill (0.0f);
    lastGains.fill (1.0f);
    lastFine.fill (1.0f); fineSm.fill (1.0f); smFineDb.fill (0.0f); designedFineDb.fill (0.0f);
    fftUsed = false;
    releaseUsed = -1.0f;
    voiceOn = false; voiceStrong = false; holdLeft = 0;
    designedDb.fill (0.0f);
    std::fill (clampEnv.begin(), clampEnv.end(), 0.0f); std::fill (clampGain.begin(), clampGain.end(), 1.0f);
    amountUsed = -1.0f;
    scFill = 0; scPhase = 0.0; scPrev = 0.0f; refPrev = 0.0f;
    midE = sideE = 0.0; sideDominant = false;
    subPos = 0;
    inWrite.store (0); inRead.store (0); outWrite.store (0); outRead.store (0);
    aa1.z1 = aa1.z2 = aa2.z1 = aa2.z2 = 0.0f;
    raa1.z1 = raa1.z2 = raa2.z1 = raa2.z2 = 0.0f;
    for (auto& m : meterBandDb) m.store (0.0f);
}

// ---------------------------------------------------------------- 2.11 release character
void CleanEngine::updateTiming (float r) noexcept
{
    // r = 0: fast (open 2 / close 10 ms, no hold, no smoothing) – best on the LIVE metric
    // r = 1: soft (open 90 ms with 12 ms unlock on confident voice, close 40 ms, hold 80 ms, smoothing)
    auto lerp = [r] (float a, float b) { return a + (b - a) * r; };
    const double frameMs = 1000.0 * frameSize / 48000.0;
    auto k = [frameMs] (float ms) { return (float) (1.0 - std::exp (-frameMs / std::max (0.1f, ms))); };
    openK       = k (lerp (2.0f, 90.0f));
    openVoiceK  = k (std::min (lerp (2.0f, 90.0f), 12.0f));
    closeK      = k (lerp (10.0f, 40.0f));
    closeVoiceK = k (lerp (10.0f, 150.0f));
    tailCloseK  = k (lerp (10.0f, 80.0f));
    holdFrames  = (int) std::lround (lerp (0.0f, 80.0f) / frameMs);
    freqSmooth  = lerp (0.0f, 0.15f);
    fineSide    = lerp (0.0f, 0.25f);
    releaseUsed = r;
}

// ---------------------------------------------------------------- mapping
void CleanEngine::bandTargets (const float* g, float attenDb, float* bandDb) const
{
    // Re-mix like a separator: out = voice + lim * rest  ->  per band gain = lim + (1 - lim) * mask
    const float lim = std::pow (10.0f, -attenDb / 20.0f);
    for (int b = 0; b < numBands; ++b)
    {
        const float m = std::clamp (g[b], 0.0f, 1.0f);
        if (attenDb <= 0.0f || m >= 1.0f) { bandDb[b] = 0.0f; continue; }
        bandDb[b] = 20.0f * std::log10 (std::max (lim + (1.0f - lim) * m, 1e-6f));
    }
}

double CleanEngine::curveDbAt (const float* bandDb, double f) const
{
    if (f <= bandCentre[0]) return bandDb[0];
    if (f >= bandCentre[numBands - 1]) return bandDb[numBands - 1];
    int i = 0;
    while (i < numBands - 2 && f >= bandCentre[(size_t) i + 1]) ++i;
    const double t = (f - bandCentre[(size_t) i]) / (bandCentre[(size_t) i + 1] - bandCentre[(size_t) i]);
    return bandDb[i] + t * (bandDb[i + 1] - bandDb[i]);
}

void CleanEngine::fft (float* re, float* im, bool inverse) noexcept
{
    const int N = dN;
    for (int i = 0; i < N; ++i)
    {
        const int r = bitrev[(size_t) i];
        if (r > i) { std::swap (re[i], re[r]); std::swap (im[i], im[r]); }
    }
    for (int len = 2; len <= N; len <<= 1)
    {
        const int half = len >> 1, step = N / len;
        for (int s = 0; s < N; s += len)
            for (int k = 0; k < half; ++k)
            {
                const float wr = twRe[(size_t) (k * step)];
                const float wi = inverse ? -twIm[(size_t) (k * step)] : twIm[(size_t) (k * step)];
                const int a = s + k, b = a + half;
                const float xr = re[b] * wr - im[b] * wi;
                const float xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr; im[b] = im[a] - xi;
                re[a] += xr; im[a] += xi;
            }
    }
    if (inverse)
    {
        const float sc = 1.0f / (float) N;
        for (int i = 0; i < N; ++i) { re[i] *= sc; im[i] *= sc; }
    }
}

bool CleanEngine::designFir (const float* bandDb, const float* fineDb, float* h) noexcept
{
    bool identity = true;
    for (int b = 0; b < numBands; ++b) if (bandDb[b] != 0.0f) { identity = false; break; }
    if (fineDb != nullptr) for (int k = 0; k < fineBins; ++k) if (fineDb[k] != 0.0f) { identity = false; break; }
    if (identity)
    {
        std::fill (h, h + firLen, 0.0f); h[0] = 1.0f;
        return true;
    }
    const int N = dN;
    float* re = dRe.data(); float* im = dIm.data();
    const double ln10over20 = std::log (10.0) / 20.0;
    // log-magnitude, piecewise linear between band centres
    int i = 0;
    for (int k = 0; k <= N / 2; ++k)
    {
        const double f = (double) k * fs / N;
        double v;
        if (f <= bandCentre[0]) v = bandDb[0];
        else if (f >= bandCentre[numBands - 1]) v = bandDb[numBands - 1];
        else
        {
            while (i < numBands - 2 && f >= bandCentre[(size_t) i + 1]) ++i;
            const double t = (f - bandCentre[(size_t) i]) / (bandCentre[(size_t) i + 1] - bandCentre[(size_t) i]);
            v = bandDb[i] + t * (bandDb[i + 1] - bandDb[i]);
        }
        if (fineDb != nullptr && f < fineMaxHz)
        {
            // FFT mode: 50 Hz bins, linear between bin centres, blended into the band curve near 5 kHz
            const double x = f / 50.0;
            const int j = std::min (fineBins - 2, (int) x);
            const double tf = std::min (1.0, x - j);
            const double vf = fineDb[j] + tf * (fineDb[j + 1] - fineDb[j]);
            const double w = std::clamp ((fineMaxHz - f) / fineBlendHz, 0.0, 1.0);
            v = w * vf + (1.0 - w) * v;
        }
        // 2.15: leave the low end alone (kick/bass bleed sits on the body of the voice; cutting
        // there tears the voice and wobbles). 0 dB below lowKeepHz, smooth fade-in up to lowFadeHz.
        // 2.18: only while the voice is present (lowVoice ~1); in gaps the low end is cut like the rest,
        // otherwise kick/bass bleed below 120 Hz stays at full level and the knob cannot go deep.
        if (lowKeepHz > 0.0f && f < lowFadeHz)
        {
            const double ramp = std::clamp ((f - lowKeepHz) / (lowFadeHz - lowKeepHz), 0.0, 1.0);
            v *= (1.0 - lowVoice) + lowVoice * ramp;
        }
        re[k] = (float) (v * ln10over20);
        im[k] = 0.0f;
        if (k > 0 && k < N / 2) { re[N - k] = re[k]; im[N - k] = 0.0f; }
    }
    fft (re, im, true);                       // real cepstrum
    for (int k = 1; k < N / 2; ++k) re[k] *= 2.0f;
    for (int k = N / 2 + 1; k < N; ++k) re[k] = 0.0f;
    for (int k = 0; k < N; ++k) im[k] = 0.0f;
    fft (re, im, false);                      // complex log spectrum of the min-phase filter
    for (int k = 0; k < N; ++k)
    {
        const float m = std::exp (re[k]);
        const float ph = im[k];
        re[k] = m * std::cos (ph); im[k] = m * std::sin (ph);
    }
    fft (re, im, true);
    for (int n = 0; n < firLen; ++n) h[n] = re[n] * taper[(size_t) n];
    return false;
}

// ---------------------------------------------------------------- side chain
float CleanEngine::computeGains (const float* frame, const float* ref, float* gains, float& keep, float* fine) noexcept
{
    if (dfn != nullptr && hasRef) kc_dfn_set_ref (dfn, ref);   // nullptr = zeros (no 3/4 this frame)
    if (dfn == nullptr) { for (int b = 0; b < numBands; ++b) gains[b] = 1.0f; for (int k = 0; k < fineBins; ++k) fine[k] = 1.0f; keep = 1.0f; return 40.0f; }
    const float l = kc_dfn_process (dfn, frame, gains);
    keep = kc_dfn_keep (dfn);
    if (kc_dfn_ok (dfn) == 0) meterModelOk.store (0, std::memory_order_relaxed);
    if (kc_dfn_fine_gains (dfn, fine, (size_t) fineBins) < (size_t) fineBins)
        for (int k = 0; k < fineBins; ++k) fine[k] = 1.0f;
    return l;
}

void CleanEngine::applyNewGains (const float* g, float lsnr, bool fromNetwork, float keep, const float* fine) noexcept
{
    const float a = std::clamp (amountTarget, 0.0f, 1.5f);
    const bool fftOn = fftTarget.load (std::memory_order_relaxed);
    { const float rr = releaseTarget.load (std::memory_order_relaxed); if (rr != releaseUsed) updateTiming (rr); }
    brutalUsed = brutalTarget.load (std::memory_order_relaxed);
    // BRUTAL: doubtful (partly voiced) bins are cut harder: mask exponent 1.5 instead of 0.75
    maskExponent = brutalUsed ? 1.5f : 0.75f;

    const int style = styleTarget.load (std::memory_order_relaxed);
    const bool styleChanged = style != styleUsed;
    if (styleChanged)
    {
        styleUsed = style;
        auto k = [] (float ms) { return (float) (1.0 - std::exp (-10.0 / ms)); };
        if (style == 1) { stOpenK = k (10.0f); stCloseK = k (60.0f); stExp = 0.75f; octaveFraction = gladkiOctave; }
        else if (style == 2) { stOpenK = k (40.0f); stCloseK = k (10.0f); stExp = 0.7f; octaveFraction = 0.0f; }
        else octaveFraction = 0.0f;
        styleJustSet = true;
    }
    if (fromNetwork && fine != nullptr)
        for (int b = 0; b < numBands; ++b) lastGains[(size_t) b] = g[b];
    if (fromNetwork)
    {   // 2.18 voice presence for LOW 120: the network keeps ~1 of 200..5000 Hz on voice, ~0 on bleed
        const float v = std::clamp ((keep - 0.10f) / 0.30f, 0.0f, 1.0f);
        lowVoice += (v > lowVoice ? 0.63f : 0.065f) * (v - lowVoice);   // open ~10 ms, close ~150 ms
    }
    if (style != 0)
    {
        if (fromNetwork && fine != nullptr)
            for (int k = 0; k < fineBins; ++k) lastFine[(size_t) k] = std::clamp (fine[k], 0.0f, 1.0f);
        applyStyle (a, g, lastFine.data());
    }
    else
    {
        // voice gate (hysteresis + hold) on the network's local SNR
        if (fromNetwork)
        {
            // singing over music: the network's local SNR stays low, so also open when the network
            // keeps a meaningful part of the vocal-band energy
            // 2.5: only fresh evidence refreshes the hold. The weak "keep" hysteresis let music in
            // short gaps keep the gate open indefinitely -> background level jumped gap to gap.
            voiceStrong = false;
            if (sideDominant) { voiceOn = false; holdLeft = 0; }
            else if (lsnr > vadOnDb || keep > keepOn) { voiceOn = true; voiceStrong = true; holdLeft = holdFrames; }
            else if (lsnr > vadOffDb && voiceOn) holdLeft = holdFrames;
            else if (holdLeft > 0) --holdLeft;
            else voiceOn = false;
        }
        std::array<float, numBands> gEff {};
        if (voiceGate && ! voiceOn) { gEff.fill (0.0f); tailBand.fill (false); }
        else
        {
            for (int b = 0; b < numBands; ++b)
            {
                const float l = g[std::max (0, b - 1)], c = g[b], r = g[std::min (numBands - 1, b + 1)];
                const float m = std::clamp ((1.0f - 2.0f * freqSmooth) * c + freqSmooth * (l + r), 0.0f, 1.0f);
                // unity (0 dB) only on frames with fresh voice evidence; during the hold tail the
                // plain mask is used, so gaps do not pass the background at full level
                // hold tail: bands still carrying the word's decay (m >= tailMask) keep the plain mask and
                // close at the slower tail rate; low-mask bands (background) get m^2 and close fast
                gEff[(size_t) b] = voiceStrong ? std::pow (std::min (1.0f, m / maskUnity), maskExponent)
                                               : (m >= tailMask ? std::pow (m, maskExponent) : m * m);
                tailBand[(size_t) b] = ! voiceStrong && voiceOn && m >= tailMask;
            }
        }

        std::array<float, numBands> tgt {};
        bandTargets (gEff.data(), amountToDb (a), tgt.data());

        float avg = 0.0f;
        for (int b = 0; b < numBands; ++b)
        {
            float& s = smDb[(size_t) b];
            const float d = tgt[(size_t) b] - s;
            s += (d > 0.0f ? (voiceStrong ? openVoiceK : openK) : (voiceStrong ? closeVoiceK : (tailBand[(size_t) b] ? tailCloseK : closeK))) * d;
            if (std::abs (tgt[(size_t) b] - s) < 0.05f) s = tgt[(size_t) b];
            meterBandDb[(size_t) b].store (s, std::memory_order_relaxed);
            avg += s;
            if (fromNetwork) lastGains[(size_t) b] = g[b];
        }
        // ---- FFT mode: the same gate / mask shaping / limit / timing, but per 50 Hz bin below 5 kHz
        if (fromNetwork && fine != nullptr)
        {
            for (int k = 0; k < fineBins; ++k)
            {
                lastFine[(size_t) k] = fine[k];
                fineSm[(size_t) k] += 0.63f * (std::clamp (fine[k], 0.0f, 1.0f) - fineSm[(size_t) k]);   // ~10 ms
            }
        }
        if (fftOn && octaveFraction > 0.0f && fromNetwork)
        {
            // fractional-octave box smoothing of the mask (DeFeedback-like smooth spectral gain)
            if (octaveFraction != octUsed) updateOctaveRanges();
            octPre[0] = 0.0;
            for (int k = 0; k < fineBins; ++k) octPre[(size_t) k + 1] = octPre[(size_t) k] + fineSm[(size_t) k];
            std::array<float, fineBins> tmp {};
            for (int k = 0; k < fineBins; ++k)
            {
                const int lo = octLo[(size_t) k], hi = octHi[(size_t) k];
                tmp[(size_t) k] = (float) ((octPre[(size_t) hi + 1] - octPre[(size_t) lo]) / (hi - lo + 1));
            }
            fineSm = tmp;
        }
        if (fftOn)
        {
            const float attenDb = amountToDb (a);
            const float lim = std::pow (10.0f, -attenDb / 20.0f);
            for (int k = 0; k < fineBins; ++k)
            {
                float tgtK = 0.0f;
                bool tail = false;
                if (attenDb > 0.0f)
                {
                    float ge = 0.0f;
                    if (! (voiceGate && ! voiceOn))
                    {
                        const float l = fineSm[(size_t) std::max (0, k - 1)], c = fineSm[(size_t) k], r = fineSm[(size_t) std::min (fineBins - 1, k + 1)];
                        const float m = std::clamp ((1.0f - 2.0f * fineSide) * c + fineSide * (l + r), 0.0f, 1.0f);
                        ge = voiceStrong ? std::pow (std::min (1.0f, m / maskUnity), maskExponent)
                                         : (m >= tailMask ? std::pow (m, maskExponent) : m * m);
                        tail = ! voiceStrong && voiceOn && m >= tailMask;
                    }
                    tgtK = ge >= 1.0f ? 0.0f : 20.0f * std::log10 (std::max (lim + (1.0f - lim) * ge, 1e-6f));
                }
                float& sk = smFineDb[(size_t) k];
                if (! fftUsed) sk = curveDbAt (smDb.data(), k * 50.0);   // switch-on: start from the band curve
                const float d = tgtK - sk;
                sk += (d > 0.0f ? (voiceStrong ? openVoiceK : openK) : (voiceStrong ? closeVoiceK : (tail ? tailCloseK : closeK))) * d;
                if (std::abs (tgtK - sk) < 0.05f) sk = tgtK;
            }
        }
        meterAvgDb.store (avg / numBands, std::memory_order_relaxed);
        meterVad.store (voiceOn ? 1.0f : 0.0f, std::memory_order_relaxed);
    }
    amountUsed = a;
    if (fromNetwork) lastLsnr = lsnr;

    // new filter: start a coefficient fade from wherever we are now
    float maxD = 0.0f;
    for (int b = 0; b < numBands; ++b) maxD = std::max (maxD, std::abs (smDb[(size_t) b] - designedDb[(size_t) b]));
    bool allZero = true;
    for (int b = 0; b < numBands; ++b) if (smDb[(size_t) b] != 0.0f) { allZero = false; break; }
    const bool fineDesign = fftOn || style != 0;
    if (fineDesign)
        for (int k = 0; k < fineBins; ++k)
        {
            maxD = std::max (maxD, std::abs (smFineDb[(size_t) k] - designedFineDb[(size_t) k]));
            if (smFineDb[(size_t) k] != 0.0f) allZero = false;
        }
    const bool modeChanged = fineDesign != fftUsed || styleChanged;
    fftUsed = fineDesign;
    if (maxD < redesignDb && ! modeChanged && ! (allZero && ! identityTo)) return;   // nothing audible changed: keep the filter
    designedDb = smDb;
    designedFineDb = smFineDb;

    std::vector<float>& nxt = hFrom;     // reuse: hFrom <- hNow, then hTo <- design
    nxt = hNow;
    const bool id = designFir (smDb.data(), fineDesign ? smFineDb.data() : nullptr, hTo.data());
    if (id && identityNow) { identityTo = true; fadePos = 1.0f; return; }
    identityTo = id;
    identityNow = false;
    fadePos = 0.0f;
}

// 2.13 smooth styles: plain per-bin mask, no gate / hold / tail tricks
void CleanEngine::applyStyle (float a, const float* g, const float* fine) noexcept
{
    const float attenDb = amountToDb (a);
    const float depth = 1.0f;   // 2.19.1: no mask deepening (2.18/2.19 cut the voice mids/top - G. 17.12); depth comes from LOW 120 in gaps + limit
    if (closeLoMs != closeLoUsed || closeHiMs != closeHiUsed || openLoMs != openLoUsed || openHiMs != openHiUsed || styleJustSet)
    {
        styleJustSet = false; closeLoUsed = closeLoMs; closeHiUsed = closeHiMs; openLoUsed = openLoMs; openHiUsed = openHiMs;
        for (int k = 0; k < fineBins; ++k)
        {
            if (openLoMs <= 0.0f || openHiMs <= 0.0f || styleUsed != 1) { stOpenBin[(size_t) k] = stOpenK; continue; }
            const double f = std::max (1000.0, k * 50.0);
            const double t = std::clamp (std::log (f / 1000.0) / std::log (8.0), 0.0, 1.0);
            const double ms = openLoMs * std::pow ((double) openHiMs / openLoMs, t);
            stOpenBin[(size_t) k] = (float) (1.0 - std::exp (-10.0 / ms));
        }
        for (int k = 0; k < fineBins; ++k)
        {
            if (closeLoMs <= 0.0f || closeHiMs <= 0.0f) { stCloseBin[(size_t) k] = stCloseK; continue; }
            const double f = std::max (100.0, k * 50.0);
            const double t = std::clamp (std::log (f / 100.0) / std::log (80.0), 0.0, 1.0);
            const double ms = closeLoMs * std::pow ((double) closeHiMs / closeLoMs, t);
            stCloseBin[(size_t) k] = (float) (1.0 - std::exp (-10.0 / ms));
        }
    }
    std::array<float, fineBins> m {};
    for (int k = 0; k < fineBins; ++k) m[(size_t) k] = fine[k];
    if (octaveFraction > 0.0f)
    {
        if (octaveFraction != octUsed) updateOctaveRanges();
        octPre[0] = 0.0;
        for (int k = 0; k < fineBins; ++k) octPre[(size_t) k + 1] = octPre[(size_t) k] + m[(size_t) k];
        for (int k = 0; k < fineBins; ++k)
        {
            const int lo = octLo[(size_t) k], hi = octHi[(size_t) k];
            m[(size_t) k] = (float) ((octPre[(size_t) hi + 1] - octPre[(size_t) lo]) / (hi - lo + 1));
        }
    }
    // 2.16 TOP TAME (G. 15.12: "piaseczek" 7-12 kHz): above ~6 kHz the network only has a few wide
    // ERB bands whose gain flutters frame to frame on cymbals = grainy rustle. (1) The top may not be
    // more open than the voice core 2-5 kHz unless the network is sure (sibilants, m > 0.7);
    // (2) the top mask is smoothed in time (~15 ms both ways) to stop the flutter.
    if (topTame)
    {
        double core = 0.0; int nc = 0;
        for (int k = 40; k <= 100; ++k) { core += m[(size_t) k]; ++nc; }
        const float cap = (float) std::sqrt (std::max (0.0, core / std::max (1, nc)));
        for (int k = 100; k < fineBins; ++k)
        {
            const float w = std::clamp ((k * 50.0f - 5000.0f) / 2000.0f, 0.0f, 1.0f);   // 5 -> 7 kHz fade-in
            float v = m[(size_t) k];
            if (v < 0.7f) v = std::min (v, cap);
            float& ts = topSm[(size_t) k];
            ts += 0.5f * (v - ts);                                                        // ~15 ms at 10 ms frames
            m[(size_t) k] = m[(size_t) k] + w * (ts - m[(size_t) k]);
        }
    }
    for (int k = 0; k < fineBins; ++k)
    {
        float tgtK = 0.0f;
        if (attenDb > 0.0f)
        {
            // 2.19 (RC 17.12: 2.18 deepened the background but thinned the voice: song -7.1 vs DFB -4.7 dB
            // at the same background): the extra depth goes only where it is not the voice - in gaps
            // (lowVoice ~0) and on clearly-background bins (m < 0.4) - the voice bins keep stExp.
            const float mk = m[(size_t) k];
            const float bg = std::max (1.0f - lowVoice, std::clamp ((0.4f - mk) / 0.3f, 0.0f, 1.0f));
            const float e = stExp * (1.0f + (depth - 1.0f) * bg);
            // 2.19: below 50 % the whole curve is scaled down (DeFeedback-like gentle low settings; 2.18 lost
            // ~2 dB of voice already at 10 % because the mask was applied in full, only the limit was small)
            // 2.22: the knob scales the network's cut in dB proportionally up to 100 % (65 % = 0.65 of it) -
            // RC 17.12: at 65 % we cut bleed 2-3x deeper than DeFeedback (-10..-14 vs -5..-6) and voice 4-6 dB more
            const float lin = std::clamp (a, 0.0f, 1.0f);
            // 2.21 VOICE GUARD (RC 17.12 per band, 65 %: voice lost 2-3 dB more than DeFeedback in 250 Hz-12 kHz,
            // 4-7 kHz voice -7.5 vs background -8.3): bins the network calls voice (m > 0.5) never go below
            // ~-4 dB (DFB-like), full knob depth only where m < 0.2 (background), blend in between.
            // 2.22 (RC clean voice/bleed split 17.12: the per-bin guard alone gave only ~0.3 dB): the guard also
            // follows singing activity (lowVoice) - while someone sings no bin goes below singFloor.
            const float voiceFloor = std::min (attenDb, voiceFloorBase + voiceFloorSlope * a);
            const float singFloor  = std::min (attenDb, singFloorBase + singFloorSlope * a);
            const float vw = std::clamp ((mk - 0.2f) / 0.3f, 0.0f, 1.0f);
            float floorK = attenDb + vw * (voiceFloor - attenDb);
            floorK = std::min (floorK, attenDb + lowVoice * (singFloor - attenDb));
            tgtK = std::clamp (lin * 20.0f * std::log10 (std::max (std::pow (mk, e), 1e-6f)), -floorK, 0.0f);
        }
        float& sk = smFineDb[(size_t) k];
        const float d = tgtK - sk;
        sk += (d > 0.0f ? stOpenBin[(size_t) k] : stCloseBin[(size_t) k]) * d;
        if (std::abs (d) < 0.05f) sk = tgtK;
    }
    // bands follow the same law (meter + band curve above the fine grid)
    float avg = 0.0f;
    for (int b = 0; b < numBands; ++b)
    {
        float tgt = 0.0f;
        if (attenDb > 0.0f) tgt = std::clamp (20.0f * std::log10 (std::max (std::pow (std::clamp (g[b], 0.0f, 1.0f), stExp), 1e-6f)), -attenDb, 0.0f);
        float& sb = smDb[(size_t) b];
        const float d = tgt - sb;
        sb += (d > 0.0f ? stOpenK : stCloseK) * d;
        if (std::abs (d) < 0.05f) sb = tgt;
        meterBandDb[(size_t) b].store (sb, std::memory_order_relaxed);
        avg += sb;
    }
    meterAvgDb.store (avg / numBands, std::memory_order_relaxed);
    meterVad.store (0.0f, std::memory_order_relaxed);
    if (dbgCurveOut != nullptr) std::copy (smFineDb.begin(), smFineDb.end(), dbgCurveOut);
}

void CleanEngine::updateOctaveRanges() noexcept
{
    octUsed = octaveFraction;
    const double half = octaveFraction > 0.0f ? std::pow (2.0, 0.5 / octaveFraction) : 1.0;
    for (int k = 0; k < fineBins; ++k)
    {
        const double f = std::max (50.0, k * 50.0);
        octLo[(size_t) k] = std::clamp ((int) std::floor (f / half / 50.0 + 0.5), 0, k);
        octHi[(size_t) k] = std::clamp ((int) std::floor (f * half / 50.0 + 0.5), k, fineBins - 1);
    }
}

void CleanEngine::onFrameComplete() noexcept
{
    // 2.18: bypassed and the glide to 0 dB is finished -> do not run the network (no CPU in bypass)
    if (bypassed.load (std::memory_order_relaxed) && amountUsed <= 0.0f) return;
    // 2.15: analysis-only level normalisation (audio path untouched, latency stays 0).
    // The network's decisions wobble more on quiet input; a slow AGC (~2 s) brings the
    // side chain up to about -24 dBFS RMS. Frozen on near-silence so the noise floor is not lifted.
    if (analysisAgc)
    {
        double e = 0.0;
        for (float v : scBuf) e += (double) v * v;
        e /= (double) frameSize;
        // 2.17 (RC 15.12: same Gladki path at raw level = 0.60 rustle, scaled to -20 dBFS = 0.27):
        // target -20 dBFS, 0..+40 dB, ~1 s, first active frame snaps (no 2 s warm-up), frozen < -70 dBFS.
        if (e > 1.0e-7)
        {
            if (agcFresh) { agcPow = e; agcFresh = false; }
            else agcPow += 0.01 * (e - agcPow);
        }
        const double target = 0.01;                        // -20 dBFS RMS
        const float gn = (float) std::clamp (std::sqrt (target / std::max (agcPow, 1e-12)), 1.0, 100.0);
        for (float& v : scBuf) v *= gn;
    }
    // 3/4 has its own level normalisation: in training the reference was set to -30..-12 dBFS RMS
    // independently of the mic, so bring it to ~-21 dBFS (slow, ~2 s, frozen on near-silence).
    // Used only when there is real signal on the bus (decided on the raw level).
    bool useRef = false;
    if (hasRef)
    {
        double e = 0.0;
        for (float v : refBuf) e += (double) v * v;
        e /= (double) frameSize;
        useRef = e > std::pow (10.0, refOnDb / 10.0);
        if (e > 1.0e-7)
        {
            if (refAgcFresh) { refAgcPow = e; refAgcFresh = false; }
            else refAgcPow += 0.01 * (e - refAgcPow);
        }
        const float gr = (float) std::clamp (std::sqrt (0.0025 / std::max (refAgcPow, 1e-12)), 0.1, 100.0);   // -26 dBFS as in eval
        for (float& v : refBuf) v *= gr;
    }
    meterRefActive.store (useRef, std::memory_order_relaxed);
    if (! useWorker)
    {
        std::array<float, numBands> g {};
        std::array<float, fineBins> fn {};
        float kp = 1.0f;
        const float l = computeGains (scBuf.data(), useRef ? refBuf.data() : nullptr, g.data(), kp, fn.data());
        applyNewGains (g.data(), l, true, kp, fn.data());
        return;
    }
    const unsigned w = inWrite.load (std::memory_order_relaxed);
    const unsigned r = inRead.load (std::memory_order_acquire);
    if (w - r >= (unsigned) queueSlots) { droppedFrames.fetch_add (1, std::memory_order_relaxed); return; }
    { auto& q = inQ[w % queueSlots]; q.sc = scBuf; q.useRef = useRef; if (useRef) q.ref = refBuf; }
    inWrite.store (w + 1, std::memory_order_release);
#if defined(__APPLE__)
    if (wakeSem != nullptr) dispatch_semaphore_signal ((dispatch_semaphore_t) wakeSem);   // RT-safe
#endif
}

void CleanEngine::consumeResults() noexcept
{
    if (! useWorker) return;
    const unsigned r = outRead.load (std::memory_order_relaxed);
    const unsigned w = outWrite.load (std::memory_order_acquire);
    if (r == w) return;
    const auto res = outQ[(w - 1) % queueSlots];   // only the newest result matters
    outRead.store (w, std::memory_order_release);
    applyNewGains (res.g.data(), res.lsnr, true, res.keep, res.fine.data());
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
#if defined(__APPLE__)
            if (wakeSem != nullptr) { dispatch_semaphore_wait ((dispatch_semaphore_t) wakeSem, dispatch_time (DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC)); continue; }
#endif
            std::this_thread::sleep_for (std::chrono::microseconds (250));
            continue;
        }
        const auto frame = inQ[r % queueSlots];   // copy, then release the slot
        inRead.store (r + 1, std::memory_order_release);

        Result res;
        res.lsnr = computeGains (frame.sc.data(), frame.useRef ? frame.ref.data() : nullptr, res.g.data(), res.keep, res.fine.data());

        const unsigned ow = outWrite.load (std::memory_order_relaxed);
        outQ[ow % queueSlots] = res;
        outWrite.store (ow + 1, std::memory_order_release);
    }
}

// ---------------------------------------------------------------- audio
void CleanEngine::process (float* const* ch, int numCh, int numSamples, int scCh, const float* const* ref, int refCh) noexcept
{
    numCh = std::min (numCh, maxCh);
    if (numCh <= 0) return;
    scCh = (scCh <= 0 || scCh > numCh) ? numCh : scCh;

    const float invCh = 1.0f / (float) scCh;
    const double outPerIn = 48000.0 / fs;
    const int L = firLen;
    int pos = 0;

    while (pos < numSamples)
    {
        if (subPos == 0)
        {
            consumeResults();

            // amount changed (e.g. host bypass glide): re-design from the last mask right away
            if (std::abs (amountTarget - amountUsed) > 0.02f || (amountTarget <= 0.0f && amountUsed > 0.0f)
                || fftTarget.load (std::memory_order_relaxed) != fftUsed
                || brutalTarget.load (std::memory_order_relaxed) != brutalUsed
                || styleTarget.load (std::memory_order_relaxed) != styleUsed)
                applyNewGains (lastGains.data(), lastLsnr, false);

            if (fadePos < 1.0f)
            {
                fadePos = std::min (1.0f, fadePos + fadeStep);
                if (fadePos >= 1.0f) { hNow = hTo; identityNow = identityTo; }
                else
                {
                    const float t = fadePos;
                    for (int k = 0; k < L; ++k) hNow[(size_t) k] = hFrom[(size_t) k] + t * (hTo[(size_t) k] - hFrom[(size_t) k]);
                }
            }
        }

        const int n = std::min (subBlock - subPos, numSamples - pos);

        // ---- side chain (mono, resampled to 48 kHz by linear interpolation)
        for (int i = 0; i < n; ++i)
        {
            float m = 0.0f;
            for (int c = 0; c < scCh; ++c) m += ch[c][pos + i];
            m *= invCh;
            if (scCh == 2) { const float sd = 0.5f * (ch[0][pos + i] - ch[1][pos + i]); midE += (double) m * m; sideE += (double) sd * sd; }
            if (needAA) { m = aa1.tick (m); m = aa2.tick (m); }
            float mr = 0.0f;
            if (refCh > 0)
            {
                for (int c = 0; c < refCh; ++c) mr += ref[c][pos + i];
                mr /= (float) refCh;
                if (needAA) { mr = raa1.tick (mr); mr = raa2.tick (mr); }
            }

            scPhase += outPerIn;
            while (scPhase >= 1.0)
            {
                scPhase -= 1.0;
                const float frac = (float) (1.0 - scPhase / outPerIn);
                const float fr = std::clamp (frac, 0.0f, 1.0f);
                refBuf[(size_t) scFill] = refPrev + (mr - refPrev) * fr;
                scBuf[(size_t) scFill++] = scPrev + (m - scPrev) * fr;
                if (scFill == frameSize)
                {
                    sideDominant = sideE > 3.0 * midE + 1e-12;
                    midE = sideE = 0.0;
                    onFrameComplete(); scFill = 0;
                }
            }
            scPrev = m; refPrev = mr;
        }

        // ---- optional lookahead: delay the audio, not the analysis
        {
            const int lt = lookTarget.load (std::memory_order_relaxed);
            if (lt != lookUsed)
            {
                lookUsed = lt;
                lookLen = std::min ((int) std::lround (lt * fs * 0.001), (int) lookBuf[0].size() - 1);
                for (auto& b : lookBuf) std::fill (b.begin(), b.end(), 0.0f);
                lookPos = 0;
            }
            if (lookLen > 0)
            {
                const int R = lookLen + 1;
                int lp = lookPos;
                for (int c = 0; c < numCh; ++c)
                {
                    float* x = ch[c] + pos; float* b = lookBuf[(size_t) c].data();
                    lp = lookPos;
                    for (int i = 0; i < n; ++i)
                    {
                        b[lp] = x[i];
                        int rp = lp - lookLen; if (rp < 0) rp += R;
                        x[i] = b[rp];
                        lp = (lp + 1 == R) ? 0 : lp + 1;
                    }
                }
                lookPos = lp;
            }
        }

        // ---- audio path: min-phase FIR, direct convolution, zero latency
        int endPos = histPos;
        for (int c = 0; c < numCh; ++c)
        {
            float* x = ch[c] + pos;
            float* hb = hist[(size_t) c].data();
            int p = histPos;
            const float* h = hNow.data();
            for (int i = 0; i < n; ++i)
            {
                p = (p == 0 ? L - 1 : p - 1);
                hb[p] = hb[p + L] = x[i];
                if (! identityNow)
                {
                    const float in = x[i], ax = std::abs (in);
                    float& env = clampEnv[(size_t) c]; float& cg = clampGain[(size_t) c];
                    env = ax > env ? ax : env * envRel;
                    float y = dot (h, hb + p, L);
                    cg += (1.0f - cg) * gainRel;
                    const float ay = std::abs (y) * cg;
                    if (safeClamp && ay > env && ay > 0.0f) cg *= env / ay;
                    x[i] = y * cg;
                }
            }
            endPos = p;
        }
        histPos = endPos;

        pos += n;
        subPos = (subPos + n) % subBlock;
    }
}

void CleanEngine::debugTargetAndRealised (const float* g, float amount,
                                          std::vector<double>& freqs,
                                          std::vector<double>& targetDb,
                                          std::vector<double>& realisedDb)
{
    std::array<float, numBands> bandDb {};
    bandTargets (g, amountToDb (amount), bandDb.data());
    std::vector<float> h ((size_t) firLen);
    designFir (bandDb.data(), nullptr, h.data());
    const int P = 192;
    freqs.resize (P); targetDb.resize (P); realisedDb.resize (P);
    for (int p = 0; p < P; ++p)
    {
        const double f = 20.0 * std::pow (1000.0, p / (double) (P - 1));
        freqs[(size_t) p] = f;
        targetDb[(size_t) p] = curveDbAt (bandDb.data(), f);
        double r = 0, im = 0;
        for (int n = 0; n < firLen; ++n) { const double w = 2 * pi * f * n / fs; r += h[(size_t) n] * std::cos (w); im -= h[(size_t) n] * std::sin (w); }
        realisedDb[(size_t) p] = 10.0 * std::log10 (r * r + im * im + 1e-30);
    }
}

} // namespace kc
