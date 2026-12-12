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
    static constexpr int queueSlots = 8;
    static constexpr int maxFir     = 2048;
    static constexpr int designN    = 8192;   // max cepstrum FFT size

    CleanEngine();
    ~CleanEngine();

    // Not real-time safe (allocates, starts the worker). Call from prepareToPlay.
    void prepare (double sampleRate, int maxChannels, bool realtimeWorker);
    void reset();
    void release();

    // amount 0..1 -> attenuation limit 0..maxAttenDb. Real-time safe.
    void setAmount (float amount01) noexcept { amountTarget = amount01; }
    static constexpr float maxAttenDb = 40.0f;
    // 2.9: knob calibrated to Supertone Clear (same % -> same background reduction on the LIVE set)
    static float knobToInternal (float a) noexcept
    {
        static constexpr float m[11] = { 0.0f, 0.15f, 0.29f, 0.43f, 0.62f, 0.75f, 0.80f, 0.87f, 0.93f, 1.0f, 1.0f };
        const float x = std::clamp (a, 0.0f, 1.0f) * 10.0f;
        const int i = std::min (9, (int) x);
        return m[i] + (m[i + 1] - m[i]) * (x - (float) i);
    }
    static float amountToDb (float a) noexcept { return knobToInternal (a) * maxAttenDb; }

    // In-place processing, channels linked. Real-time safe.
    void process (float* const* channels, int numChannels, int numSamples, int sideChainChannels = -1) noexcept;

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
    bool designFir (const float* bandDb, float* h) noexcept;   // returns true if identity
    void fft (float* re, float* im, bool inverse) noexcept;

    void onFrameComplete() noexcept;
    void consumeResults() noexcept;
    float computeGains (const float* frame, float* gains, float& keep) noexcept;
    void applyNewGains (const float* gains, float lsnr, bool fromNetwork, float keep = 1.0f) noexcept;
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
    float lastLsnr = 0.0f;
    bool  voiceOn = false, voiceStrong = false;
    float tailCloseK = 0.1f;
    std::array<bool, numBands> tailBand {};
    int   holdLeft = 0, holdFrames = 30;
    float openK = 1.0f, closeK = 0.2f, closeVoiceK = 0.06f;

    // side chain
    KcDfn* dfn = nullptr;
    std::array<float, frameSize> scBuf {};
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
    LP2 aa1, aa2;
    bool needAA = false;

    // worker hand-off (single producer / single consumer, wait-free on the audio side)
    bool useWorker = false;
    std::array<std::array<float, frameSize>, queueSlots> inQ {};
    std::atomic<unsigned> inWrite { 0 }, inRead { 0 };
    struct Result { std::array<float, numBands> g {}; float lsnr = 0.0f; float keep = 1.0f; };
    std::array<Result, queueSlots> outQ {};
    std::atomic<unsigned> outWrite { 0 }, outRead { 0 };
    std::thread worker;
    std::atomic<bool> workerRun { false };
};

} // namespace kc
