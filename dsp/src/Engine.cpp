// SPDX-License-Identifier: Proprietary
#include "vd/Engine.h"

#include <algorithm>
#include <cmath>

namespace vd {

namespace { constexpr int kChunk = 256; }

void Engine::prepare (double sampleRate, int maxBlockSize, int numChannels)
{
    sr = sampleRate;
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
    return latencyFor (prm);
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
    // Enabling or disabling a latency-bearing stage restarts it from silence.
    const bool wantRestorer = prm.declipOn || prm.declickOn;
    if (wantRestorer != restorerActive) { rs.reset(); restorerActive = wantRestorer; }
    if (prm.denoiseOn != denoiseActive) { dn.reset(); denoiseActive = prm.denoiseOn; }

    // Input gain (smoothed per sample).
    const double inTarget = std::pow (10.0, prm.inputGainDb / 20.0);
    const double outTarget = std::pow (10.0, prm.outputGainDb / 20.0);
    const double sm = std::exp (-1.0 / (0.02 * sr));
    double g = inGain;
    for (int i = 0; i < n; ++i)
    {
        g = sm * g + (1.0 - sm) * inTarget;
        for (int c = 0; c < numCh; ++c)
            ch[c][i] = (float) (ch[c][i] * g);
    }
    inGain = g;

    // Dry copy for mix / delta.
    for (int c = 0; c < numCh; ++c)
        std::copy (ch[c], ch[c] + n, dryBlock[(size_t) c].begin());

    // Wet chain.
    if (restorerActive) rs.process (ch, numCh, n, prm);
    if (prm.lowCutOn || prm.plosiveAmountDb > 0.01f) lb.process (ch, numCh, n, prm);
    if (prm.humOn) hm.process (ch, numCh, n, prm);
    if (prm.feedbackOn) fb.process (ch, numCh, n, prm);
    if (denoiseActive) dn.process (ch, numCh, n, prm);

    // Dry path aligned with the wet path. The declip headroom is part of the "intended" level,
    // so it is applied to the dry signal as well (delta then contains only what was removed).
    const int lat = latencySamples();
    const double dryGain = prm.declipOn ? std::pow (10.0, prm.declipHeadroomDb / 20.0) : 1.0;
    const double mixTarget = std::clamp ((double) prm.mix, 0.0, 1.0);
    double m = mixSm, og = outGain;
    for (int i = 0; i < n; ++i)
    {
        m = sm * m + (1.0 - sm) * mixTarget;
        og = sm * og + (1.0 - sm) * outTarget;
        const int readPos = (dryPos - lat + dryLen) % dryLen;
        for (int c = 0; c < numCh; ++c)
        {
            dryLine[(size_t) c][(size_t) dryPos] = dryBlock[(size_t) c][(size_t) i];
            const double dry = dryLine[(size_t) c][(size_t) readPos] * dryGain;
            const double wet = ch[c][i];
            double y = prm.delta ? dry - wet : m * wet + (1.0 - m) * dry;
            ch[c][i] = (float) (y * og);
        }
        dryPos = (dryPos + 1) % dryLen;
    }
    mixSm = m;
    outGain = og;
}

} // namespace vd
