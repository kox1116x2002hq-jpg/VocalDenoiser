// SPDX-License-Identifier: Proprietary
#include "vd/Modules.h"

#include <algorithm>
#include <cmath>

namespace vd {

void FeedbackSuppressor::prepare (double sampleRate, int numChannels)
{
    // Guard against a missing or bogus sample rate (the size loops below would not end).
    sr = safeSampleRate (sampleRate);
    nch = std::min (numChannels, kMaxChannels);
    fftSize = 4096;
    while (fftSize * 48000.0 / sr > 4096 * 1.5 && fftSize > 1024) fftSize >>= 1;   // keep ~12 Hz bins
    while (fftSize * 48000.0 / sr < 4096 / 1.5 && fftSize < (1 << 16)) fftSize <<= 1;
    hop = fftSize / 4;
    fft.prepare (fftSize);
    ring.assign ((size_t) fftSize, 0.0f);
    spec.assign ((size_t) fftSize, {});
    magDb.assign ((size_t) fftSize / 2 + 1, -200.0);
    sortTmp.assign (128, 0.0);
    window.resize ((size_t) fftSize);
    for (int i = 0; i < fftSize; ++i)
        window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * kPi * i / fftSize);
    reset();
}

void FeedbackSuppressor::reset()
{
    std::fill (ring.begin(), ring.end(), 0.0f);
    ringPos = hopCount = 0;
    for (auto& nt : notches) nt = {};
    for (auto& c : cands) c = {};
    for (auto& c : filters) for (auto& b : c) { b.reset(); b.setCoeffs (BiquadCoeffs::identity()); }
}

int FeedbackSuppressor::activeNotches() const noexcept
{
    int k = 0;
    for (auto& nt : notches) if (nt.used && nt.gainDb < -0.5) ++k;
    return k;
}

void FeedbackSuppressor::analyse (const Params& p) noexcept
{
    const int K = fftSize / 2 + 1;
    for (int i = 0; i < fftSize; ++i)
        spec[(size_t) i] = { window[(size_t) i] * ring[(size_t) ((ringPos + i) % fftSize)], 0.0 };
    fft.forward (spec.data());
    const double norm = 2.0 / (0.5 * fftSize);
    for (int k = 0; k < K; ++k)
        magDb[(size_t) k] = 20.0 * std::log10 (std::abs (spec[(size_t) k]) * norm + 1e-12);

    const double binHz = sr / fftSize;
    const double sens = std::clamp ((double) p.feedbackSensitivity, 0.0, 1.0);
    const double prominence = 30.0 - 18.0 * sens;              // dB above the local median
    const int needHops = (int) std::lround (5.0 + (1.0 - sens) * 10.0);   // ~0.2 s at 0.5
    const double tolBins = p.feedbackTracking ? 3.0 : 1.2;
    const int kLo = (int) std::ceil (100.0 / binHz), kHi = std::min (K - 34, (int) (std::min (16000.0, 0.45 * sr) / binHz));

    for (auto& c : cands) c.seen = false;

    for (int k = std::max (kLo, 34); k < kHi; ++k)
    {
        const double m = magDb[(size_t) k];
        if (m < -70.0 || m < magDb[(size_t) k - 1] || m < magDb[(size_t) k + 1] || m < magDb[(size_t) k - 2] || m < magDb[(size_t) k + 2])
            continue;

        // Local median of the neighbourhood, excluding the peak itself.
        int cnt = 0;
        for (int j = k - 32; j <= k + 32; ++j)
            if (std::abs (j - k) > 3)
                sortTmp[(size_t) cnt++] = magDb[(size_t) j];
        std::nth_element (sortTmp.begin(), sortTmp.begin() + cnt / 2, sortTmp.begin() + cnt);
        if (m - sortTmp[(size_t) (cnt / 2)] < prominence)
            continue;

        // Parabolic interpolation of the peak frequency.
        const double a = magDb[(size_t) k - 1], b = m, c = magDb[(size_t) k + 1];
        const double den = a - 2.0 * b + c;
        const double off = std::abs (den) > 1e-9 ? 0.5 * (a - c) / den : 0.0;
        const double hz = (k + off) * binHz;

        // A voice is harmonic: a peak with a strong neighbour in its harmonic family (2f, 3f,
        // f/2, f/3, within 15 dB) belongs to a sung or spoken note, not to howling, which is
        // close to a pure tone.
        auto levelAt = [&] (double f) {
            const int kk = (int) std::lround (f / binHz);
            if (kk < 2 || kk + 1 >= K) return -200.0;
            return std::max ({ magDb[(size_t) kk - 1], magDb[(size_t) kk], magDb[(size_t) kk + 1] });
        };
        const double fam = m - 15.0;
        if (levelAt (2 * hz) > fam || levelAt (3 * hz) > fam || levelAt (hz / 2) > fam || levelAt (hz / 3) > fam)
            continue;

        // Match to an existing candidate.
        Candidate* best = nullptr;
        for (auto& cd : cands)
            if (cd.count > 0 && ! cd.seen && std::abs (cd.hz - hz) <= tolBins * binHz)
                { best = &cd; break; }
        if (best == nullptr)
            for (auto& cd : cands)
                if (cd.count == 0) { best = &cd; best->count = 0; break; }
        if (best == nullptr)
            continue;
        best->hz = hz;
        best->count++;
        best->seen = true;
    }

    const int holdHops = (int) std::lround (p.feedbackHoldS * sr / hop);
    const int maxN = std::clamp (p.feedbackMaxNotches, 1, kMaxNotches);

    for (auto& cd : cands)
    {
        if (! cd.seen) { cd.count = 0; continue; }
        if (cd.count < needHops) continue;

        Notch* target = nullptr;
        for (int i = 0; i < maxN; ++i)
            if (notches[(size_t) i].used && std::abs (notches[(size_t) i].hz - cd.hz) <= tolBins * binHz)
                { target = &notches[(size_t) i]; break; }
        if (target == nullptr)
            for (int i = 0; i < maxN; ++i)
                if (! notches[(size_t) i].used) { target = &notches[(size_t) i]; *target = {}; target->used = true; target->hz = cd.hz; break; }
        if (target == nullptr)
            continue;
        if (p.feedbackTracking)
            target->hz = cd.hz;
        target->holdHops = holdHops;
    }

    // Ramp notch depth: about 3 hops to reach full depth, release over ~0.5 s after hold.
    const double depth = p.feedbackDepthDb;
    const double attackStep = depth / 3.0;
    const double releaseStep = std::max (0.1, depth * hop / (0.5 * sr));
    for (int i = 0; i < kMaxNotches; ++i)
    {
        auto& nt = notches[(size_t) i];
        if (! nt.used) continue;
        if (i >= maxN) nt.holdHops = 0;
        if (nt.holdHops > 0)
        {
            nt.holdHops--;
            nt.gainDb = std::max (-depth, nt.gainDb - attackStep);
        }
        else
        {
            nt.gainDb = std::min (0.0, nt.gainDb + releaseStep);
            if (nt.gainDb >= -0.01)
                nt = {};
        }
    }
    refreshFilters (p);
}

void FeedbackSuppressor::refreshFilters (const Params& p) noexcept
{
    const double q = p.feedbackTracking ? 8.0 : 25.0;
    for (int i = 0; i < kMaxNotches; ++i)
    {
        const auto& nt = notches[(size_t) i];
        const auto co = nt.used && nt.gainDb < -0.01 ? BiquadCoeffs::peaking (sr, nt.hz, q, nt.gainDb)
                                                       : BiquadCoeffs::identity();
        for (int c = 0; c < kMaxChannels; ++c)
            filters[(size_t) c][(size_t) i].setCoeffs (co);
    }
}

void FeedbackSuppressor::process (float* const* ch, int numCh, int n, const Params& p) noexcept
{
    numCh = std::min (numCh, nch);
    int i = 0;
    while (i < n)
    {
        const int todo = std::min (n - i, hop - hopCount);

        // Analysis input (mono sum, before the notches so that detection is not masked).
        for (int j = 0; j < todo; ++j)
        {
            double x = 0.0;
            for (int c = 0; c < numCh; ++c) x += ch[c][i + j];
            ring[(size_t) ringPos] = (float) (x / std::max (1, numCh));
            ringPos = (ringPos + 1) % fftSize;
        }

        for (int c = 0; c < numCh; ++c)
        {
            auto& f = filters[(size_t) c];
            float* x = ch[c] + i;
            for (int k = 0; k < kMaxNotches; ++k)
            {
                if (! notches[(size_t) k].used) continue;
                auto& b = f[(size_t) k];
                for (int j = 0; j < todo; ++j)
                    x[j] = (float) b.process (x[j]);
                b.sanitize();
            }
        }

        hopCount += todo;
        i += todo;
        if (hopCount >= hop)
        {
            hopCount = 0;
            analyse (p);
        }
    }
}

} // namespace vd
