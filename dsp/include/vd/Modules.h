// SPDX-License-Identifier: Proprietary
// Processing modules of the vocal denoiser. None of them allocates memory or locks after
// prepare(); every process() call works on float buffers in place.
#pragma once

#include "vd/Ar.h"
#include "vd/Biquad.h"
#include "vd/Fft.h"
#include "vd/Params.h"

#include <array>
#include <atomic>
#include <complex>
#include <vector>

namespace vd {

constexpr int kMaxChannels = 2;

// A missing or bogus host sample rate (0, negative, NaN) falls back to 48 kHz, so sizes
// derived from it stay finite and loops over them end.
inline double safeSampleRate (double sr) noexcept
{
    return (sr >= 1000.0 && sr <= 1.0e6) ? sr : 48000.0;
}

//==============================================================================
// Low cut (Butterworth high-pass) and plosive / wind suppression (system C).
// The plosive stage subtracts a gain-controlled part of the low band:
//   y = x - (1 - g) * LP(x)
// so that it is an exact pass-through whenever no reduction is applied.
class LowBand
{
public:
    void prepare (double sampleRate, int numChannels);
    void reset();
    void process (float* const* ch, int numCh, int n, const Params& p) noexcept;

    float currentReductionDb() const noexcept { return lastGrDb; }
    // True while the plosive gain is still gliding back to unity after Amount went to 0.
    bool isReleasing() const noexcept { return gainSm < 1.0 - 1e-6; }

private:
    void updateFilters (const Params& p);

    double sr = 48000.0;
    int nch = 0;
    std::array<std::array<Biquad, 4>, kMaxChannels> hpf {};
    std::array<std::array<Biquad, 2>, kMaxChannels> lp {};
    int numHpfStages = 0;
    double env = 0.0;
    double gainSm = 1.0;
    float lastGrDb = 0.0f;
    float cachedLowCutHz = -1.0f, cachedXoverHz = -1.0f;
    int cachedSlope = -1;
};

//==============================================================================
// Hum and buzz removal with a bank of peaking cuts at the harmonics of f0 (system A).
class HumRemover
{
public:
    static constexpr int kMaxHarmonics = 40;

    void prepare (double sampleRate, int numChannels);
    void reset();
    void process (float* const* ch, int numCh, int n, const Params& p) noexcept;

    double detectedBaseHz() const noexcept { return autoBase; }

private:
    void updateFilters (double f0, const Params& p, bool resetMoved);
    void runDetector (const float* const* ch, int numCh, int n) noexcept;

    double sr = 48000.0;
    int nch = 0;
    std::array<std::array<Biquad, 2 * kMaxHarmonics>, kMaxChannels> bank {};
    std::array<double, 2 * kMaxHarmonics> bankFreq {};
    int numActive = 0;
    // When the base frequency jumps (auto decision, 50/60/manual switch) the old bank keeps
    // running and is crossfaded into the new one, so the switch does not click.
    std::array<std::array<Biquad, 2 * kMaxHarmonics>, kMaxChannels> oldBank {};
    int oldNumActive = 0, xfadeLeft = 0, xfadeLen = 1;
    double cachedF0 = -1.0;
    float cachedR = -1.0f, cachedQ = -1.0f, cachedTaper = -1.0f;
    int cachedH = -1;

    // Goertzel detector for 50 Hz vs 60 Hz families.
    static constexpr int kDet = 8;
    std::array<double, kDet> detCoeff {}, s1 {}, s2 {}, detEnergy {};
    int detCount = 0, detLength = 0;
    double autoBase = 0.0;   // 0 = not decided yet: both 50 and 60 Hz families are cut
};

//==============================================================================
// Automatic detection and notching of howling / steady tones (system A: 12, 13).
class FeedbackSuppressor
{
public:
    static constexpr int kMaxNotches = 12;

    void prepare (double sampleRate, int numChannels);
    void reset();
    void process (float* const* ch, int numCh, int n, const Params& p) noexcept;

    int activeNotches() const noexcept;

private:
    void analyse (const Params& p) noexcept;
    void refreshFilters (const Params& p) noexcept;

    struct Notch { double hz = 0.0, gainDb = 0.0; int holdHops = 0; bool used = false; };
    struct Candidate { double hz = 0.0; int count = 0; bool seen = false; };

    double sr = 48000.0;
    int nch = 0, fftSize = 4096, hop = 1024, ringPos = 0, hopCount = 0;
    Fft fft;
    std::vector<float> ring;
    std::vector<std::complex<double>> spec;
    std::vector<double> magDb, window, sortTmp;
    std::array<Notch, kMaxNotches> notches {};
    std::array<Candidate, 32> cands {};
    std::array<std::array<Biquad, kMaxNotches>, kMaxChannels> filters {};
};

//==============================================================================
// Declipper + declicker sharing one look-ahead buffer (systems E: 01 and D: 03, 04, 10).
// Adds a fixed latency of latencySamples() while enabled.
class Restorer
{
public:
    void prepare (double sampleRate, int numChannels);
    void reset();
    void process (float* const* ch, int numCh, int n, const Params& p) noexcept;

    int latencySamples() const noexcept { return S + D; }
    int repairedClicks() const noexcept { return clickCount; }
    int repairedClips() const noexcept { return clipCount; }

private:
    struct Channel
    {
        std::vector<float> buf;     // [history C][segment S][look-ahead D]
        std::vector<float> outQ;    // fixed-latency output FIFO
        std::vector<double> ef, eb, resHist;
        int write = 0, qRead = 0, qWrite = 0, resHistPos = 0, resHistFill = 0;
        int clipUntil = 0, clickUntil = 0;
        double peakHold = 0.0;
        ArModel ar;
    };

    void processSegment (Channel& c, const Params& p) noexcept;
    void declip (Channel& c, const Params& p) noexcept;
    void declick (Channel& c, const Params& p) noexcept;
    void hermite (float* x, int a, int b, double thr) noexcept;

    double sr = 48000.0;
    int nch = 0, C = 1024, S = 64, D = 0, P = 24, maxLenAbs = 0, bufLen = 0, qLen = 0;
    std::array<Channel, kMaxChannels> chans;
    std::vector<double> sortTmp;
    int clickCount = 0, clipCount = 0;
};

//==============================================================================
// STFT Wiener-filter noise reduction with decision-directed a-priori SNR (system B).
// Latency equals the frame size N (512 / 1024 / 2048 at 48 kHz).
class Denoiser
{
public:
    void prepare (double sampleRate, int numChannels, LatencyMode mode);
    void reset();
    void process (float* const* ch, int numCh, int n, const Params& p) noexcept;

    int latencySamples() const noexcept { return N; }
    LatencyMode mode() const noexcept { return currentMode; }

    // Noise profile (learned), one value per bin, shared by all channels.
    int numBins() const noexcept { return K; }
    // Direct access for the thread that runs process(), or while processing is stopped.
    const std::vector<double>& learnedProfile() const noexcept { return learned; }
    // Safe from any thread.
    bool hasLearnedProfile() const noexcept { return learnedFrames.load (std::memory_order_acquire) > 0; }
    // Call only while process() is not running (prepare time / suspended processing).
    void setLearnedProfile (const std::vector<double>& profile, int frames);
    // Copies the last committed profile and the latency mode it belongs to. Safe to call from
    // any thread while process() runs on another one: the audio thread publishes a copy
    // without ever waiting (it retries on its next frame if a reader holds the copy), and the
    // reader waits only for that short copy. May allocate (resizes out). Returns false when
    // there is no profile yet.
    bool snapshotLearnedProfile (std::vector<double>& out, LatencyMode& modeOut) const;
    // Current noise estimate in use (for display), averaged over channels.
    void copyNoiseEstimate (std::vector<double>& out) const;

private:
    void processFrame (int numCh, const Params& p) noexcept;
    void tryPublish() noexcept;

    struct Channel
    {
        std::vector<float> in, out;
        std::vector<std::complex<double>> spec;
        std::vector<double> power, gainPrev, gammaPrev, gainSm, S, Smin, Stmp, pSpeech, lambda;
    };

    double sr = 48000.0;
    int nch = 0, N = 512, H = 128, K = 257, pos = 0, hopCounter = 0, frameCount = 0, minWin = 0;
    LatencyMode currentMode = LatencyMode::low;
    Fft fft;
    std::vector<double> win, tmp;
    std::array<Channel, kMaxChannels> chans;
    std::vector<double> learned, learnedAcc;
    std::atomic<int> learnedFrames { 0 };
    int accFrames = 0;
    bool wasLearning = false;

    // Copy of the learned profile handed to other threads. pubLock: 0 free, 1 audio thread
    // writing, 2 reader copying.
    std::vector<double> published;
    LatencyMode publishedMode = LatencyMode::low;
    int publishedFrames = 0;
    mutable std::atomic<int> pubLock { 0 };
    std::atomic<bool> publishPending { false };
};

} // namespace vd
