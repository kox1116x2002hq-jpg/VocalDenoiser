// SPDX-License-Identifier: Proprietary
#include "vd/Modules.h"

#include <algorithm>
#include <cmath>

namespace vd {

void HumRemover::prepare (double sampleRate, int numChannels)
{
    sr = safeSampleRate (sampleRate);
    nch = std::min (numChannels, kMaxChannels);

    // Detector: 50/100/150/250 Hz against 60/120/180/300 Hz, decided every 0.25 s.
    const double freqs[kDet] = { 50, 100, 150, 250, 60, 120, 180, 300 };
    for (int i = 0; i < kDet; ++i)
        detCoeff[(size_t) i] = 2.0 * std::cos (2.0 * kPi * freqs[i] / sr);
    detLength = (int) (0.25 * sr);   // decide every 0.25 s (4 Hz resolution separates 50/60)
    xfadeLen = std::max (1, (int) std::lround (0.03 * sr));   // 30 ms crossfade on f0 jumps
    cachedF0 = -1.0;
    reset();
}

void HumRemover::reset()
{
    for (auto& c : bank) for (auto& b : c) b.reset();
    for (auto& c : oldBank) for (auto& b : c) b.reset();
    bankFreq.fill (0.0);
    numActive = oldNumActive = xfadeLeft = 0;
    s1.fill (0.0); s2.fill (0.0); detEnergy.fill (0.0);
    detCount = 0;
    autoBase = 0.0;
    cachedF0 = -1.0;
}

void HumRemover::updateFilters (double f0, const Params& p, bool resetMoved)
{
    const int H = std::clamp (p.humHarmonics, 1, kMaxHarmonics);
    numActive = 0;
    // f0 == 0: auto mode before the first decision, cut both mains families.
    const double bases[2] = { f0 > 0.0 ? f0 : 50.0, f0 > 0.0 ? 0.0 : 60.0 };
    for (double base : bases)
    for (int k = 1; k <= H && base > 0.0; ++k)
    {
        const double f = base * k;
        if (f >= 0.45 * sr)
            break;
        // Higher harmonics get shallower cuts (taper). Q grows with k, so every notch has the same
        // bandwidth in Hz as the fundamental one: voice harmonics between them are left alone.
        const double t = H > 1 ? (double) (k - 1) / (H - 1) : 0.0;
        const double depth = p.humReductionDb * (1.0 - 0.75 * p.humTaper * t);
        const double q = std::max (1.0, (double) p.humQ * k);
        const auto co = depth > 0.01 ? BiquadCoeffs::peaking (sr, f, q, -depth) : BiquadCoeffs::identity();
        // A filter that now sits at another frequency starts from rest (its old state belongs
        // to another resonance); the crossfade from the old bank hides its start.
        const bool moved = std::abs (bankFreq[(size_t) numActive] - f) > 1e-9;
        for (int c = 0; c < kMaxChannels; ++c)
        {
            auto& bq = bank[(size_t) c][(size_t) numActive];
            if (resetMoved && moved)
                bq.reset();
            bq.setCoeffs (co);
        }
        bankFreq[(size_t) numActive] = f;
        ++numActive;
    }
    for (int k = numActive; k < 2 * kMaxHarmonics; ++k)
    {
        if (bankFreq[(size_t) k] != 0.0)
            for (auto& c : bank) c[(size_t) k].reset();
        bankFreq[(size_t) k] = 0.0;
    }

    cachedF0 = f0;
    cachedH = p.humHarmonics;
    cachedR = p.humReductionDb;
    cachedQ = p.humQ;
    cachedTaper = p.humTaper;
}

void HumRemover::runDetector (const float* const* ch, int numCh, int n) noexcept
{
    for (int i = 0; i < n; ++i)
    {
        double x = 0.0;
        for (int c = 0; c < numCh; ++c)
            x += ch[c][i];
        for (int d = 0; d < kDet; ++d)
        {
            const double s = x + detCoeff[(size_t) d] * s1[(size_t) d] - s2[(size_t) d];
            s2[(size_t) d] = s1[(size_t) d];
            s1[(size_t) d] = s;
        }
        if (++detCount >= detLength)
        {
            double e50 = 0.0, e60 = 0.0;
            for (int d = 0; d < kDet; ++d)
            {
                const double a = s1[(size_t) d], b = s2[(size_t) d];
                const double e = a * a + b * b - detCoeff[(size_t) d] * a * b;
                (d < 4 ? e50 : e60) += e;
            }
            // Switch only with a clear (6 dB) majority, so music does not flip the decision.
            if (e50 > 4.0 * e60 && e50 > 1e-6) autoBase = 50.0;
            else if (e60 > 4.0 * e50 && e60 > 1e-6) autoBase = 60.0;
            s1.fill (0.0); s2.fill (0.0);
            detCount = 0;
        }
    }
}

void HumRemover::process (float* const* ch, int numCh, int n, const Params& p) noexcept
{
    numCh = std::min (numCh, nch);

    double f0 = 50.0;
    switch (p.humBase)
    {
        case HumBase::autoDetect: runDetector (ch, numCh, n); f0 = autoBase; break;
        case HumBase::hz50: f0 = 50.0; break;
        case HumBase::hz60: f0 = 60.0; break;
        case HumBase::manual: f0 = std::clamp ((double) p.humManualHz, 20.0, 1000.0); break;
    }

    // A jump of the base frequency (auto decision, or a switch between 50 / 60 / manual) is
    // crossfaded: the old bank keeps filtering for 30 ms while the new one takes over. Small
    // moves (turning the manual knob) just update the coefficients.
    const bool jump = cachedF0 >= 0.0 && f0 != cachedF0
                      && (cachedF0 == 0.0 || f0 == 0.0 || std::abs (f0 - cachedF0) > 1.0);
    if (jump && numActive > 0)
    {
        oldBank = bank;
        oldNumActive = numActive;
        xfadeLeft = xfadeLen;
    }
    if (f0 != cachedF0 || p.humHarmonics != cachedH || p.humReductionDb != cachedR
        || p.humQ != cachedQ || p.humTaper != cachedTaper)
        updateFilters (f0, p, jump);

    const int fadeStart = xfadeLeft;
    for (int c = 0; c < numCh; ++c)
    {
        auto& b = bank[(size_t) c];
        auto& ob = oldBank[(size_t) c];
        float* x = ch[c];
        int left = fadeStart;
        for (int i = 0; i < n; ++i)
        {
            const double in = x[i];
            double v = in;
            for (int k = 0; k < numActive; ++k)
                v = b[(size_t) k].process (v);
            if (left > 0)
            {
                double o = in;
                for (int k = 0; k < oldNumActive; ++k)
                    o = ob[(size_t) k].process (o);
                const double w = 1.0 - (double) left / xfadeLen;   // 0 -> 1
                v = w * v + (1.0 - w) * o;
                --left;
            }
            x[i] = (float) v;
        }
        for (int k = 0; k < numActive; ++k)
            b[(size_t) k].sanitize();
        for (int k = 0; k < oldNumActive; ++k)
            ob[(size_t) k].sanitize();
    }
    xfadeLeft = std::max (0, fadeStart - n);
}

} // namespace vd
