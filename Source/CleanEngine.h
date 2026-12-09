#pragma once
// Kolektyw Clean 2 – zero-latency neural noise reduction.
//
// Audio path:  input -> cascade of 32 SVF filters (low shelf, 30 bells, high shelf) -> output.
//              No look-ahead, no FFT in the audio path => 0 samples latency.
// Side chain:  mono sum -> 48 kHz -> DeepFilterNet3 low-latency (MIT/Apache, zero look-ahead)
//              every 10 ms -> 32 ERB gains -> re-mix with attenuation limit
//              (out = voice + lim * rest) -> least-squares map to filter gains -> smoothing.
// The network runs on a worker thread (real-time mode) or inline (offline / tests).

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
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
    static constexpr int subBlock   = 16;     // coefficient update interval (samples)
    static constexpr int gridPoints = 192;    // least-squares evaluation grid
    static constexpr int queueSlots = 8;

    CleanEngine();
    ~CleanEngine();

    // Not real-time safe (allocates, starts the worker). Call from prepareToPlay.
    void prepare (double sampleRate, int maxChannels, bool realtimeWorker);
    void reset();
    void release();

    // amount 0..1 -> attenuation limit 0..maxAttenDb. Real-time safe.
    void setAmount (float amount01) noexcept { amountTarget = amount01; }
    static constexpr float maxAttenDb = 40.0f;
    static float amountToDb (float a) noexcept { return a * maxAttenDb; }

    // In-place processing, channels linked. Real-time safe.
    void process (float* const* channels, int numChannels, int numSamples, int sideChainChannels = -1) noexcept;

    bool isModelLoaded() const noexcept { return dfn != nullptr; }

    // Metering (UI thread reads)
    std::array<std::atomic<float>, numBands> meterBandDb {};
    std::atomic<float> meterAvgDb { 0.0f };
    std::atomic<float> meterVad   { 0.0f };    // 0..1 from the network's local SNR
    std::atomic<int>   droppedFrames { 0 };

    // tuning (public for tests)
    float openMs = 2.0f, closeMs = 25.0f;

    // Diagnostics for tests
    void   debugTargetAndRealised (const float* bandGainsLin, float amount,
                                   std::vector<double>& freqs, std::vector<double>& targetDb,
                                   std::vector<double>& realisedDb);
    static void erbBandWidths (int* widthsOut);   // bins (50 Hz) per band, same as libDF erb_fb

private:
    enum class Kind { lowShelf, bell, highShelf };
    struct FilterDef { Kind kind; double freq; double q; };
    struct Coeffs { float a1 = 1, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0; };
    struct State  { float ic1 = 0, ic2 = 0; };

    void designFilters();
    void buildSolver();
    static Coeffs makeCoeffs (const FilterDef& d, double sampleRate, double gainDb);
    static double responseDb (const FilterDef& d, double sampleRate, double gainDb, double f);
    void realisedOnGrid (const float* filterDb, float* out) const;
    void bandTargets (const float* gains, float attenDb, float* bandDb) const;
    void gridTarget (const float* bandDb, float* t) const;
    void solveFilters (const float* bandDb, float* filterDbOut) const;

    void onFrameComplete() noexcept;                       // audio thread
    void consumeResults() noexcept;                        // audio thread
    float computeGains (const float* frame, float* gains) noexcept;   // any thread
    void applyNewGains (const float* gains, float lsnr) noexcept;
    void updateCoeffs() noexcept;
    void workerLoop();

    double fs = 48000.0;
    int maxCh = 2;

    std::array<double, numBands> bandCentre {};
    std::array<FilterDef, numBands> defs {};
    std::array<Coeffs,   numBands> coeffs {};
    std::vector<std::array<State, numBands>> states;   // per channel

    std::vector<float> solver;          // numBands x gridPoints
    std::array<double, gridPoints> gridFreq {};
    std::array<double, gridPoints> gridTan {};
    std::array<int,    gridPoints> gridIdx {};
    std::array<float,  gridPoints> gridFrac {};

    std::array<float, numBands> curDb {}, tgtDb {};     // filter gains (dB)
    std::array<float, numBands> lastGains {};
    float lastLsnr = 0.0f;
    bool  newTarget = false;
    float openCoef = 0.5f, closeCoef = 0.05f;

    // side chain
    KcDfn* dfn = nullptr;
    std::array<float, frameSize> scBuf {};
    int scFill = 0;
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
    struct Result { std::array<float, numBands> g {}; float lsnr = 0.0f; };
    std::array<Result, queueSlots> outQ {};
    std::atomic<unsigned> outWrite { 0 }, outRead { 0 };
    std::thread worker;
    std::atomic<bool> workerRun { false };
};

} // namespace kc
