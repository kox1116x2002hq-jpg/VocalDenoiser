// SPDX-License-Identifier: Proprietary
#include "vd/Modules.h"

#include <algorithm>
#include <cmath>

namespace vd {

void LowBand::prepare (double sampleRate, int numChannels)
{
    sr = safeSampleRate (sampleRate);
    nch = std::min (numChannels, kMaxChannels);
    cachedLowCutHz = cachedXoverHz = -1.0f;
    cachedSlope = -1;
    reset();
}

void LowBand::reset()
{
    for (auto& c : hpf) for (auto& b : c) b.reset();
    for (auto& c : lp) for (auto& b : c) b.reset();
    env = 0.0;
    gainSm = 1.0;
    lastGrDb = 0.0f;
}

void LowBand::updateFilters (const Params& p)
{
    const double fc = std::clamp ((double) p.lowCutHz, 10.0, 0.45 * sr);
    BiquadCoeffs st[4];
    if (p.lowCutSlope <= 12)
    {
        numHpfStages = 1;
        st[0] = BiquadCoeffs::highpass (sr, fc, 0.70710678);
    }
    else if (p.lowCutSlope <= 24)
    {
        numHpfStages = 2;
        st[0] = BiquadCoeffs::highpass (sr, fc, 0.54119610);
        st[1] = BiquadCoeffs::highpass (sr, fc, 1.30656296);
    }
    else
    {
        numHpfStages = 4;
        st[0] = BiquadCoeffs::highpass (sr, fc, 0.50979558);
        st[1] = BiquadCoeffs::highpass (sr, fc, 0.60134489);
        st[2] = BiquadCoeffs::highpass (sr, fc, 0.89997622);
        st[3] = BiquadCoeffs::highpass (sr, fc, 2.56291545);
    }
    for (int c = 0; c < kMaxChannels; ++c)
        for (int s = 0; s < 4; ++s)
            hpf[(size_t) c][(size_t) s].setCoeffs (st[s]);

    const auto lpc = BiquadCoeffs::lowpass (sr, std::clamp ((double) p.plosiveCrossoverHz, 20.0, 0.45 * sr), 0.70710678);
    for (int c = 0; c < kMaxChannels; ++c)
        for (auto& b : lp[(size_t) c])
            b.setCoeffs (lpc);

    cachedLowCutHz = p.lowCutHz;
    cachedXoverHz = p.plosiveCrossoverHz;
    cachedSlope = p.lowCutSlope;
}

void LowBand::process (float* const* ch, int numCh, int n, const Params& p) noexcept
{
    numCh = std::min (numCh, nch);
    if (p.lowCutHz != cachedLowCutHz || p.lowCutSlope != cachedSlope || p.plosiveCrossoverHz != cachedXoverHz)
        updateFilters (p);

    if (p.lowCutOn)
        for (int c = 0; c < numCh; ++c)
        {
            auto& st = hpf[(size_t) c];
            float* x = ch[c];
            for (int i = 0; i < n; ++i)
            {
                double v = x[i];
                for (int s = 0; s < numHpfStages; ++s)
                    v = st[(size_t) s].process (v);
                x[i] = (float) v;
            }
            for (auto& b : st) b.sanitize();
        }

    const bool plosiveOn = p.plosiveAmountDb > 0.01f;
    if (! plosiveOn && gainSm >= 1.0 - 1e-6)
    {
        // Fully released: clear the low-pass and envelope so a later re-enable starts clean.
        if (env != 0.0 || gainSm != 1.0)
        {
            for (auto& c : lp) for (auto& b : c) b.reset();
            env = 0.0;
            gainSm = 1.0;
        }
        lastGrDb = 0.0f;
        return;
    }
    // Amount just turned to 0 while reducing: keep running with a target gain of 1 so the
    // gain glides back at the Release rate instead of jumping, then the branch above resets.

    // Envelope of the low band (linked across channels: the loudest channel drives the gain).
    const double atk = std::exp (-1.0 / (std::max (0.05, (double) p.plosiveAttackMs) * 1e-3 * sr));
    const double rel = std::exp (-1.0 / (std::max (1.0, (double) p.plosiveReleaseMs) * 1e-3 * sr));
    const double thrLin = std::pow (10.0, p.plosiveThresholdDb / 20.0);
    const double maxGr = plosiveOn ? (double) p.plosiveAmountDb : 0.0;
    // 0.5 ms de-zipper on the gain; after Amount went to 0 the gain returns at the Release rate.
    const double gSmooth = plosiveOn ? std::exp (-1.0 / (0.0005 * sr)) : rel;
    float maxGrSeen = 0.0f;

    for (int i = 0; i < n; ++i)
    {
        double lows[kMaxChannels] = { 0.0, 0.0 };
        double peak = 0.0;
        for (int c = 0; c < numCh; ++c)
        {
            double v = ch[c][i];
            for (auto& b : lp[(size_t) c])
                v = b.process (v);
            lows[c] = v;
            peak = std::max (peak, std::abs (v));
        }

        env = peak > env ? atk * env + (1.0 - atk) * peak : rel * env + (1.0 - rel) * peak;

        double grDb = 0.0;
        if (plosiveOn && env > thrLin)
            grDb = std::min (maxGr, 20.0 * std::log10 (env / thrLin));
        const double g = std::pow (10.0, -grDb / 20.0);
        gainSm = gSmooth * gainSm + (1.0 - gSmooth) * g;
        maxGrSeen = std::max (maxGrSeen, (float) grDb);

        const double k = 1.0 - gainSm;
        if (k > 1e-6)
            for (int c = 0; c < numCh; ++c)
                ch[c][i] = (float) (ch[c][i] - k * lows[c]);
    }

    for (auto& c : lp) for (auto& b : c) b.sanitize();
    lastGrDb = maxGrSeen;
    if (! plosiveOn && gainSm >= 1.0 - 1e-6)
    {
        for (auto& c : lp) for (auto& b : c) b.reset();
        env = 0.0;
        gainSm = 1.0;
    }
}

} // namespace vd
