// SPDX-License-Identifier: Proprietary
// The complete vocal denoiser: input gain -> restorer (declip, declick) -> low band
// (low cut, plosive) -> hum -> feedback -> broadband denoise -> mix / delta -> output gain.
#pragma once

#include "vd/Modules.h"
#include "vd/Params.h"

#include <vector>

namespace vd {

class Engine
{
public:
    // Allocates everything. Call from a non-real-time thread.
    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    // Copies parameters for the next process() call. Changing the latency mode reallocates
    // the denoiser, so the plugin applies it only from prepare().
    void setParams (const Params& p) noexcept;
    const Params& params() const noexcept { return prm; }

    // Processes in place. Any block size (including 0) is accepted.
    void process (float* const* channels, int numChannels, int numSamples) noexcept;

    // Latency of the processing that is running right now. After a stage is switched on or
    // off this follows latencyFor(params()) once the short switch fade has passed.
    int latencySamples() const noexcept;
    // Latency that the given parameter set would produce.
    int latencyFor (const Params& p) const noexcept;

    Denoiser& denoiser() noexcept { return dn; }
    const Restorer& restorer() const noexcept { return rs; }
    const HumRemover& hum() const noexcept { return hm; }
    const FeedbackSuppressor& feedback() const noexcept { return fb; }
    const LowBand& lowBand() const noexcept { return lb; }

private:
    void processChunk (float* const* ch, int numCh, int n) noexcept;
    void applyStageSwitch() noexcept;
    void recoverFromNonFinite() noexcept;

    Params prm;
    double sr = 48000.0;
    int nch = 0, maxBlock = 0, maxLatency = 0;
    LowBand lb;
    HumRemover hm;
    FeedbackSuppressor fb;
    Restorer rs;
    Denoiser dn;

    bool restorerActive = false, denoiseActive = false;

    // Switching a latency-bearing stage on or off (see processChunk): fade out, switch while
    // muted until the new path is filled, fade in.
    enum class SwitchPhase { idle, fadeOut, mute, fadeIn };
    SwitchPhase phase = SwitchPhase::idle;
    double switchGain = 1.0, fadeStep = 1.0;
    int muteLeft = 0;

    // Dry path delay (aligned with the wet path for mix and delta).
    std::vector<std::vector<float>> dryLine;
    int dryPos = 0, dryLen = 0;
    std::vector<std::vector<float>> dryBlock;
    double inGain = 1.0, outGain = 1.0, mixSm = 1.0;
};

} // namespace vd
