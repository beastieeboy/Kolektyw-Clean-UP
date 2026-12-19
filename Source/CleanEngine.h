#pragma once
// Kolektyw Clean 2 – zero-latency neural noise reduction.
//
// Audio path:  input -> time-varying MINIMUM-PHASE FIR (direct convolution, no block delay)
//              -> output. No look-ahead, no FFT block in the audio path => 0 samples latency.
// Side chain:  mono sum -> 48 kHz -> DeepFilterNet3 low-latency (MIT/Apache, zero look-ahead,
//              full ERB-mask + deep-filter stages) every 10 ms -> 32 ERB band gains measured as
//              sqrt(E_enhanced / E_noisy) -> re-mix with attenuation limit
//              (out = voice + lim * rest) -> smoothing -> min-phase FIR design (cepstrum).
// Filter changes are applied by interpolating FIR coefficients over a few milliseconds.

#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

struct KcDfn;

namespace kc
{

class CleanEngine
{
public:
    static constexpr int numBands   = 32;     // DeepFilterNet ERB bands
    static constexpr int frameSize  = 480;    // DFN hop @ 48 kHz (10 ms)
    static constexpr int subBlock   = 16;     // coefficient interpolation step (samples)
    static constexpr int queueSlots = 64;   // 2.18: was 8 - REAPER anticipative FX / big buffers dropped frames
    static constexpr int maxFir     = 2048;
    static constexpr int designN    = 8192;   // max cepstrum FFT size
    // FFT mode: per-bin mask (50 Hz bins) instead of the 32 ERB bands; 2.11: full band
    static constexpr int fineBins   = 481;    // bins 0..480 = 0..24000 Hz
    static constexpr double fineMaxHz = 24000.0, fineBlendHz = 500.0;

    CleanEngine();
    ~CleanEngine();

    // Not real-time safe (allocates, starts the worker). Call from prepareToPlay.
    void prepare (double sampleRate, int maxChannels, bool realtimeWorker);
    void reset();
    void release();

    // amount 0..1 -> attenuation limit 0..maxAttenDb. Real-time safe.
    void setAmount (float amount01) noexcept { amountTarget = amount01; }
    // FFT switch: false = 32 ERB bands (as before), true = fine per-bin mask below 5 kHz
    void setFftMode (bool on) noexcept { fftTarget.store (on, std::memory_order_relaxed); }
    // 2.11 Release character 0..1: 0 = fast (10 ms, no hold, no smoothing), 1 = soft (slow open, hold, smoothing)
    void setRelease (float r01) noexcept { releaseTarget.store (std::clamp (r01, 0.0f, 1.0f), std::memory_order_relaxed); }
    // 2.12: like DeFeedback (floor ~ -18 dB) the knob goes smoothly to -24 dB; BRUTAL extends it to -40 dB
    static constexpr float maxAttenDb = 24.0f, brutalAttenDb = 40.0f;
    // 2.18: amount 0..1.5 (knob 0..150 %). Limit 24 dB at 100 %, 36 dB at 150 %.
    float amountToDb (float a) const noexcept { return std::clamp (a, 0.0f, 1.5f) * (brutalUsed ? brutalAttenDb : maxAttenDb); }
    // 2.18 (RC 16.12: 2.17 Gladki stuck at -4.5 dB background above 50 %, DeFeedback -13 dB at 100 %):
    // the network mask, not the limit, was the bottleneck. Above 35 % the knob also deepens the mask
    // (mask exponent x depthScale): 1 up to 35 %, 2.2 at 100 %, 3.2 at 150 %. Calibrated to DeFeedback later.
    static float depthScale (float a) noexcept
    {
        a = std::clamp (a, 0.0f, 1.5f);
        if (a <= 0.35f) return 1.0f;
        if (a <= 1.0f) return 1.0f + (a - 0.35f) / 0.65f * 1.2f;
        return 2.2f + (a - 1.0f) / 0.5f * 1.0f;
    }
    void setBrutal (bool on) noexcept { brutalTarget.store (on, std::memory_order_relaxed); }
    // 2.13 styles (blind-listening winners 14.12): 0 = classic (2.12 gate path),
    // 1 = SMOOTH ("laczony", blind round 3 winner: open 10 / close 60 ms, 1/3 oct, g^0.8),
    // 2 = CALM ("lagodny": open 40 / close 10 ms, no f smoothing, g^0.7). No gate, no hold.
    void setStyle (int s) noexcept { styleTarget.store (std::clamp (s, 0, 2), std::memory_order_relaxed); }
    // 2.12: optional lookahead 0..3 ms. The audio path is delayed, the analysis is not, so the
    // gain decision comes that much earlier relative to the sound. Report via latencySamples().
    void setLookaheadMs (int ms) noexcept { lookTarget.store (std::clamp (ms, 0, maxLookMs), std::memory_order_relaxed); }
    int  latencySamples() const noexcept { return (int) std::lround (lookTarget.load (std::memory_order_relaxed) * fs * 0.001); }
    static constexpr int maxLookMs = 3;

    // In-place processing, channels linked. Real-time safe.
    // 2.15: ref = optional 3/4 side-chain bus (band WITHOUT the vocal), refChannels 0 = none.
    // Analysis only; it never reaches the audio path.
    void process (float* const* channels, int numChannels, int numSamples, int sideChainChannels = -1,
                  const float* const* ref = nullptr, int refChannels = 0) noexcept;
    bool modelHasRef() const noexcept { return hasRef; }
    std::atomic<bool> meterRefActive { false };   // 3/4 signal present in the last frame
    float refOnDb = -70.0f;                        // 3/4 frame RMS above this = reference used

    bool isModelLoaded() const noexcept { return dfn != nullptr; }
    int  firLength() const noexcept { return firLen; }

    // Metering (UI thread reads)
    std::array<std::atomic<float>, numBands> meterBandDb {};
    std::atomic<float> meterAvgDb { 0.0f };
    std::atomic<float> meterVad   { 0.0f };    // 0..1 from the network's local SNR
    std::atomic<int>   droppedFrames { 0 };

    // tuning (public for tests); set before prepare()
    float openMs = 2.0f, closeMs = 25.0f, fadeMs = 4.0f;
    // voice gate: outside sung/spoken phrases the background is held at the full limit
    float vadOnDb = 6.0f, vadOffDb = 0.0f, holdMs = 80.0f;
    float keepOn = 0.15f, keepOff = 0.10f;
    float tailMask = 0.30f, tailCloseMs = 80.0f;   // 2.7: word tails vs background in the hold tail   // fraction of vocal-band energy kept by the network
    bool  voiceGate = true;
    float maskExponent = 0.75f;     // < 1 protects the voice (softer mask)
    float maskUnity = 0.75f;        // mask at/above this -> exactly 1 (0 dB): confident voice is untouched
    float closeVoiceMs = 150.0f;    // slower closing while a phrase is running (less pumping)
    float freqSmooth = 0.15f;       // neighbour-band weight

    // Diagnostics for tests: target vs realised magnitude (dB) for given band gains
    void debugTargetAndRealised (const float* bandGainsLin, float amount,
                                 std::vector<double>& freqs, std::vector<double>& targetDb,
                                 std::vector<double>& realisedDb);
    static void erbBandWidths (int* widthsOut);   // bins (50 Hz) per band, same as libDF erb_fb

private:
    void bandTargets (const float* gains, float attenDb, float* bandDb) const;
    double curveDbAt (const float* bandDb, double f) const;
    bool designFir (const float* bandDb, const float* fineDb, float* h) noexcept;   // returns true if identity; fineDb may be null
    void fft (float* re, float* im, bool inverse) noexcept;

    void onFrameComplete() noexcept;
    void consumeResults() noexcept;
    float computeGains (const float* frame, const float* ref, float* gains, float& keep, float* fine) noexcept;
    void applyNewGains (const float* gains, float lsnr, bool fromNetwork, float keep = 1.0f, const float* fine = nullptr) noexcept;
    void workerLoop();

    double fs = 48000.0;
    int maxCh = 2;
    int firLen = 512;
    int fadeLen = 192;
    int dN = 4096;                          // cepstrum FFT size in use
    std::array<float, numBands> designedDb {};
    // output clamp: |y| never above the recent input peak
    std::vector<float> clampEnv, clampGain;
    float envRel = 0.999f, gainRel = 0.99f;

    std::array<double, numBands> bandCentre {};

    // design scratch (preallocated, used on the audio thread)
    std::vector<float> dRe, dIm, twRe, twIm;
    std::vector<int> bitrev;
    std::vector<float> taper;

    // FIR state
    std::vector<float> hFrom, hTo, hNow;
    bool  identityTo = true, identityNow = true;
    float fadePos = 1.0f, fadeStep = 0.1f;
    std::vector<std::vector<float>> hist;   // per channel, 2 * firLen (mirrored ring)
    int histPos = 0;

    std::array<float, numBands> smDb {};    // smoothed band gains (dB)
    std::array<float, numBands> lastGains {};
    std::array<float, fineBins> lastFine {}, fineSm {}, smFineDb {}, designedFineDb {};
    std::atomic<bool> fftTarget { false };
    std::atomic<float> releaseTarget { 0.2f };
    std::atomic<bool> brutalTarget { false };
    std::atomic<int> lookTarget { 0 };
    std::atomic<int> styleTarget { 0 };
    int styleUsed = -1;
    float stOpenK = 0.63f, stCloseK = 0.08f, stExp = 0.8f;
    std::array<float, fineBins> stCloseBin {};
    std::array<float, fineBins> stOpenBin {};
    float openLoUsed = -1.0f, openHiUsed = -1.0f;
    float closeLoUsed = -1.0f, closeHiUsed = -1.0f;
    bool styleJustSet = true;
    void applyStyle (float a, const float* g, const float* fine) noexcept;
    int lookUsed = 0, lookLen = 0, lookPos = 0;
    std::vector<std::vector<float>> lookBuf;   // per channel ring, max 3 ms
    bool brutalUsed = false;
    float releaseUsed = -1.0f;
    float openVoiceK = 1.0f, fineSide = 0.0f;
public:
    // 2.13: fractional-octave smoothing of the per-bin mask (0 = off, 3 = 1/3 octave)
    float octaveFraction = 0.0f;
    float gladkiOctave = 6.0f;   // 2.23: Gladki frequency smoothing (3 = 1/3 oct, 6 = 1/6 oct; 0 = none)
    bool analysisAgc = true;
    float lowKeepHz = 120.0f, lowFadeHz = 200.0f;
    float lowVoice = 1.0f;   // 2.18: 0..1 voice presence (smoothed) - LOW 120 protects the low end only while singing
    // 2.15: frequency-dependent close (release) like DeFeedback: fast in the lows, slower up top.
    // closeLoMs at <= 100 Hz, closeHiMs at >= 8 kHz, log-frequency in between. <= 0 = one time for all.
    float closeLoMs = 0.0f, closeHiMs = 0.0f;   // 15.12 eval: 40->200 made us SLOWER than DeFeedback (network adds 100-200 ms) -> one 60 ms close until shorter mid/top times are judged
    // 2.20: frequency-dependent OPEN (attack) - G. 17.12 "mids/top annoy more than DeFeedback":
    // fast mask re-opening up top = flutter. openLoMs at <= 1 kHz, openHiMs at >= 8 kHz, log in between.
    // Close stays one 60 ms time (15.12: we already release slower than DFB in mid/top). <= 0 = style time.
    float openLoMs = 10.0f, openHiMs = 10.0f;   // 2.25: flat 10 ms open (RC 19.12: 2.20 band-dependent open loses 2-4 dB on phrase onsets vs same net in RC Gladki)
    float voiceFloorBase = 2.5f, voiceFloorSlope = 2.5f;
    float singFloorBase = 3.0f, singFloorSlope = 4.0f;   // 2.22: while singing no bin below base+slope*a dB (65 % ~5.6, 100 % 7, 150 % 9)   // 2.21: voice bins floor = base + slope*a dB (65 % ~4 dB); <=0 base+slope = off
    double agcPow = 0.01, refAgcPow = 0.0025;
    bool agcFresh = true, refAgcFresh = true;
    std::atomic<int> meterModelOk { 1 };   // 2.18: 0 = model missing or panicked -> UI shows MODEL ERROR
    std::atomic<bool> bypassed { false };
    bool safeClamp = true;   // 2.18: output never louder than input peak (can be switched off to test the rustle)  // 2.18: host/plugin bypass -> network not run once the glide is done
    float* dbgCurveOut = nullptr;   // diagnostics: receives smFineDb (481) after every network frame
    float redesignDb = 0.5f;   // 2.17: redesign the FIR only when some bin moved >= this (was 0.1 dB: every frame)
    bool topTame = true;   // 2.16: calm 7-12 kHz rustle (cap by voice core 2-5 kHz + time smoothing)
    std::array<float, fineBins> topSm {};
private:
    std::array<int, fineBins> octLo {}, octHi {};
    std::array<double, fineBins + 1> octPre {};
    float octUsed = -1.0f;
    void updateOctaveRanges() noexcept;
    void updateTiming (float r) noexcept;
    bool fftUsed = false;
    float lastLsnr = 0.0f;
    bool  voiceOn = false, voiceStrong = false;
    float tailCloseK = 0.1f;
    std::array<bool, numBands> tailBand {};
    int   holdLeft = 0, holdFrames = 30;
    float openK = 1.0f, closeK = 0.2f, closeVoiceK = 0.06f;

    // side chain
    KcDfn* dfn = nullptr;
    std::array<float, frameSize> scBuf {};
    std::array<float, frameSize> refBuf {};
    float refPrev = 0.0f;
    bool hasRef = false;
    int scFill = 0;
    double midE = 0.0, sideE = 0.0;
    bool sideDominant = false;      // frame energy mostly in L-R: background by definition
    double scPhase = 0.0;
    float scPrev = 0.0f;
    float amountTarget = 0.5f, amountUsed = -1.0f;
    int subPos = 0;

    struct LP2 { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void setup (double f, double q, double fs);
        float tick (float x) noexcept { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    LP2 aa1, aa2, raa1, raa2;
    bool needAA = false;

    // worker hand-off (single producer / single consumer, wait-free on the audio side)
    bool useWorker = false;
    struct Frame { std::array<float, frameSize> sc {}; std::array<float, frameSize> ref {}; bool useRef = false; };
    std::array<Frame, queueSlots> inQ {};
    std::atomic<unsigned> inWrite { 0 }, inRead { 0 };
    struct Result { std::array<float, numBands> g {}; std::array<float, fineBins> fine {}; float lsnr = 0.0f; float keep = 1.0f; };
    std::array<Result, queueSlots> outQ {};
    std::atomic<unsigned> outWrite { 0 }, outRead { 0 };
    std::thread worker;
    std::atomic<bool> workerRun { false };
    void* wakeSem = nullptr;   // 2.18: dispatch semaphore (macOS) - worker sleeps until a frame arrives
};

} // namespace kc
