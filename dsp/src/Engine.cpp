// SPDX-License-Identifier: Proprietary
#include "vd/Engine.h"

#include <algorithm>
#include <cmath>
#include "vd/Finite.h"

namespace vd {

namespace {
constexpr int kChunk = 256;
constexpr double kSwitchFadeMs = 5.0;
inline bool finite (float v) noexcept { return isFiniteBits (v); }
}

void Engine::prepare (double sampleRate, int maxBlockSize, int numChannels)
{
    sr = safeSampleRate (sampleRate);
    nch = std::clamp (numChannels, 1, kMaxChannels);
    maxBlock = std::max (1, maxBlockSize);

    lb.prepare (sr, nch);
    hm.prepare (sr, nch);
    fb.prepare (sr, nch);
    rs.prepare (sr, nch);
    dn.prepare (sr, nch, prm.latencyMode);

    // Largest possible latency: restorer + the biggest STFT frame.
    Denoiser probe;
    probe.prepare (sr, 1, LatencyMode::quality);
    maxLatency = rs.latencySamples() + probe.latencySamples();

    dryLen = maxLatency + kChunk + 1;
    dryLine.assign ((size_t) nch, std::vector<float> ((size_t) dryLen, 0.0f));
    dryBlock.assign ((size_t) nch, std::vector<float> ((size_t) kChunk, 0.0f));
    reset();
}

void Engine::reset()
{
    lb.reset();
    hm.reset();
    fb.reset();
    rs.reset();
    dn.reset();
    for (auto& d : dryLine) std::fill (d.begin(), d.end(), 0.0f);
    dryPos = 0;
    inGain = std::pow (10.0, prm.inputGainDb / 20.0);
    outGain = std::pow (10.0, prm.outputGainDb / 20.0);
    mixSm = prm.mix;
    restorerActive = prm.declipOn || prm.declickOn;
    denoiseActive = prm.denoiseOn;
    phase = SwitchPhase::idle;
    switchGain = 1.0;
    muteLeft = 0;
    fadeStep = 1.0 / std::max (1.0, kSwitchFadeMs * 1e-3 * sr);
}

void Engine::recoverFromNonFinite() noexcept
{
    // A non-finite value got into a module's state (should not happen after the input
    // sanitising, but a filter can still blow up on pathological settings). Restart the
    // modules from silence so the plugin recovers by itself instead of staying silent / NaN.
    lb.reset();
    hm.reset();
    fb.reset();
    rs.reset();
    dn.reset();
    for (auto& d : dryLine) std::fill (d.begin(), d.end(), 0.0f);
}

void Engine::applyStageSwitch() noexcept
{
    const bool wantRestorer = prm.declipOn || prm.declickOn;
    if (wantRestorer != restorerActive) { if (wantRestorer) rs.reset(); restorerActive = wantRestorer; }
    if (prm.denoiseOn != denoiseActive) { if (prm.denoiseOn) dn.reset(); denoiseActive = prm.denoiseOn; }
    // Stay muted until every stage after the switch point has been refilled with signal from
    // the new path (at most the new total latency), plus a little margin.
    muteLeft = latencySamples() + 64;
    phase = SwitchPhase::mute;
}

void Engine::setParams (const Params& p) noexcept
{
    prm = p;
}

int Engine::latencyFor (const Params& p) const noexcept
{
    int l = 0;
    if (p.declipOn || p.declickOn) l += rs.latencySamples();
    if (p.denoiseOn) l += dn.latencySamples();
    return l;
}

int Engine::latencySamples() const noexcept
{
    int l = 0;
    if (restorerActive) l += rs.latencySamples();
    if (denoiseActive) l += dn.latencySamples();
    return l;
}

void Engine::process (float* const* channels, int numChannels, int numSamples) noexcept
{
    const int numCh = std::min (numChannels, nch);
    int done = 0;
    while (done < numSamples)
    {
        const int n = std::min (kChunk, numSamples - done);
        float* ptr[kMaxChannels] = { nullptr, nullptr };
        for (int c = 0; c < numCh; ++c)
            ptr[c] = channels[c] + done;
        processChunk (ptr, numCh, n);
        done += n;
    }
}

void Engine::processChunk (float* const* ch, int numCh, int n) noexcept
{
    // Switching a latency-bearing stage (restorer, denoiser) on or off moves the output in
    // time by its latency and starts it from an empty buffer. Doing that abruptly clicks (and
    // spikes in Delta). Instead: fade the output out (5 ms), switch while silent, stay muted
    // until the new path is filled, then fade back in (5 ms). The host is told the new
    // latency by the plugin in the meantime.
    const bool wantRestorer = prm.declipOn || prm.declickOn;
    const bool wantChange = wantRestorer != restorerActive || prm.denoiseOn != denoiseActive;
    if (wantChange)
    {
        if (phase == SwitchPhase::idle || phase == SwitchPhase::fadeIn)
            phase = SwitchPhase::fadeOut;
        if ((phase == SwitchPhase::fadeOut && switchGain <= 0.0) || phase == SwitchPhase::mute)
            applyStageSwitch();
    }

    // Input gain (smoothed per sample). Non-finite input samples (NaN / Inf from a broken
    // upstream plugin) are replaced by silence so they never reach the filter states.
    const double inTarget = std::pow (10.0, prm.inputGainDb / 20.0);
    const double outTarget = std::pow (10.0, prm.outputGainDb / 20.0);
    const double sm = std::exp (-1.0 / (0.02 * sr));
    double g = inGain;
    for (int i = 0; i < n; ++i)
    {
        g = sm * g + (1.0 - sm) * inTarget;
        for (int c = 0; c < numCh; ++c)
        {
            const float v = ch[c][i];
            ch[c][i] = finite (v) ? (float) (v * g) : 0.0f;
        }
    }
    inGain = g;

    // Dry copy for mix / delta.
    for (int c = 0; c < numCh; ++c)
        std::copy (ch[c], ch[c] + n, dryBlock[(size_t) c].begin());

    // Wet chain.
    if (restorerActive) rs.process (ch, numCh, n, prm);
    if (prm.lowCutOn || prm.plosiveAmountDb > 0.01f || lb.isReleasing()) lb.process (ch, numCh, n, prm);
    if (prm.humOn) hm.process (ch, numCh, n, prm);
    if (prm.feedbackOn) fb.process (ch, numCh, n, prm);
    if (denoiseActive) dn.process (ch, numCh, n, prm);

    // Dry path aligned with the wet path. The declip headroom is part of the "intended" level,
    // so it is applied to the dry signal as well (delta then contains only what was removed).
    const int lat = latencySamples();
    const double dryGain = prm.declipOn ? std::pow (10.0, prm.declipHeadroomDb / 20.0) : 1.0;
    const double mixTarget = std::clamp ((double) prm.mix, 0.0, 1.0);
    double m = mixSm, og = outGain, sg = switchGain;
    bool bad = false;
    for (int i = 0; i < n; ++i)
    {
        m = sm * m + (1.0 - sm) * mixTarget;
        og = sm * og + (1.0 - sm) * outTarget;
        switch (phase)
        {
            case SwitchPhase::idle: break;
            case SwitchPhase::fadeOut: sg = std::max (0.0, sg - fadeStep); break;
            case SwitchPhase::mute:
                sg = 0.0;
                if (--muteLeft <= 0) phase = SwitchPhase::fadeIn;
                break;
            case SwitchPhase::fadeIn:
                sg += fadeStep;
                if (sg >= 1.0) { sg = 1.0; phase = SwitchPhase::idle; }
                break;
        }
        const int readPos = (dryPos - lat + dryLen) % dryLen;
        for (int c = 0; c < numCh; ++c)
        {
            dryLine[(size_t) c][(size_t) dryPos] = dryBlock[(size_t) c][(size_t) i];
            const double dry = dryLine[(size_t) c][(size_t) readPos] * dryGain;
            const double wet = ch[c][i];
            double y = prm.delta ? dry - wet : m * wet + (1.0 - m) * dry;
            const float out = (float) (y * og * sg);
            bad |= ! finite (out);
            ch[c][i] = out;
        }
        dryPos = (dryPos + 1) % dryLen;
    }
    mixSm = m;
    outGain = og;
    switchGain = sg;

    if (bad)
    {
        for (int c = 0; c < numCh; ++c)
            std::fill (ch[c], ch[c] + n, 0.0f);
        recoverFromNonFinite();
    }
}

} // namespace vd
