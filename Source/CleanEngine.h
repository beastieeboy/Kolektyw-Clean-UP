#pragma once
// Kolektyw Clean – zero-latency neural noise reduction engine.
//
// Audio path:  input -> cascade of 22 SVF filters (low shelf, 20 bells, high shelf) -> output.
//              No look-ahead, no FFT in the audio path => 0 samples latency.
// Side chain:  mono sum -> (resample to 48 kHz) -> RNNoise (BSD, ~88k params) every 10 ms
//              -> 22 band gains -> least-squares mapping to filter gains -> short ramp.
//
// No allocation and no locks on the audio thread.

#include <array>
#include <cmath>
#include <atomic>
#include <memory>
#include <vector>

struct DenoiseState;

namespace kc
{

class CleanEngine
{
public:
    static constexpr int numBands   = 22;     // RNNoise gain points
    static constexpr int frameSize  = 480;    // RNNoise hop @ 48 kHz (10 ms)
    static constexpr int subBlock   = 16;     // coefficient update interval (samples)
    static constexpr int gridPoints = 160;    // least-squares evaluation grid

    CleanEngine();
    ~CleanEngine();

    // Not real-time safe (allocates). Call from prepareToPlay.
    void prepare (double sampleRate, int maxChannels);
    void reset();

    // amount 0..1 (0 = transparent). Real-time safe.
    void setAmount (float amount01) noexcept { amountTarget = amount01; }

    // In-place processing, channels linked. Real-time safe.
    void process (float* const* channels, int numChannels, int numSamples, int sideChainChannels = -1) noexcept;

    // Metering (UI thread reads)
    std::array<std::atomic<float>, numBands> meterBandDb {};
    std::atomic<float> meterAvgDb { 0.0f };
    std::atomic<float> meterVad   { 0.0f };

    // Diagnostics for tests
    void debugTargetAndRealised (const float* bandGainsLin, float amount,
                                 std::vector<double>& freqs,
                                 std::vector<double>& targetDb,
                                 std::vector<double>& realisedDb);

    double realisedDbAt (const float* bandGainsLin, float amount, double freq);

private:
    enum class Kind { lowShelf, bell, highShelf };
    struct FilterDef { Kind kind; double freq; double q; };
    struct Coeffs { float a1 = 1, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0; };
    struct State  { float ic1 = 0, ic2 = 0; };

    void designFilters();
    void buildSolver();
    static Coeffs makeCoeffs (const FilterDef& d, double sampleRate, double gainDb);
    static double responseDb (const FilterDef& d, double sampleRate, double gainDb, double f);
    void runSideChainFrame();
    void bandMaskDb (const float* bandGainsLin, float* outDb) const;
    static float amountCurve (float a) noexcept { return a <= 0.0f ? 0.0f : std::pow (a, 1.2f); }
    std::array<float, numBands> depthDb {};
    float bandSmooth = 0.75f;
    void computeFilterTargets (const float* bandGainsLin, float amount, float* outDb) const;
    void updateCoeffs() noexcept;
    void realisedOnGrid (const float* filterDb, float* out) const;
    int refineIterations = 2;

    double fs = 48000.0;
    int maxCh = 2;

    std::array<FilterDef, numBands> defs {};
    std::array<Coeffs,   numBands> coeffs {};
    std::vector<std::array<State, numBands>> states;   // per channel

    // least-squares mapping: filterDb = solver * targetDbOnGrid
    std::vector<float> solver;          // numBands x gridPoints
    std::array<double, gridPoints> gridFreq {};
    std::array<double, gridPoints> gridTan {};
    std::array<int,    gridPoints> gridIdx {};
    std::array<float,  gridPoints> gridFrac {};

    // gains (dB) of each filter: current, target, per-subblock step
    std::array<float, numBands> curDb {};          // filter dB at amount 1 (diagnostics)
    std::array<float, numBands> mTgt {}, mCur {};   // speech presence per band
    float mAtk = 0.1f, mRel = 0.01f;
    float vadSm = 0.0f;
public:
    float vadLo = 0.25f, vadHi = 0.65f, bandWeight = 1.0f;
private:
    std::vector<float> bandToFilter;                // numBands x numBands

    // side chain
    DenoiseState* rnn = nullptr;
    std::array<float, frameSize> scBuf {};
    int scFill = 0;
    double scPhase = 0.0;
    float scPrev = 0.0f;
    std::array<float, numBands> bandGains {};
    float amountTarget = 0.8f, amountCur = 0.0f;

    // onset protection
public:
    bool onsetProtect = false;
    float onsetRatio = 2.8f;            // +9 dB above background
private:
    float envFast = 0, envBg = 0, atkFast = 0, relFast = 0, riseBg = 0, fallBg = 0;
    float openState = 0, openCur = 0, openDecay = 0.999f;
    int holdLeft = 0, holdSamples = 0;
    int splitAt = -1, scConsumed = 0;
    bool forceUpdate = false;

    struct LP2 { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void setup (double f, double q, double fs);
        float tick (float x) noexcept { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
    LP2 aa1, aa2;
    bool needAA = false;
    int subPos = 0;
};

} // namespace kc
