// SPDX-License-Identifier: Proprietary
#include "vd/Modules.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vd {

namespace {
constexpr double kMaxRepairMs = 8.0;   // upper end of Max Clip Length / Max Click Length
constexpr int kMaxUnknown = 512;       // LSAR system size cap (keeps the worst case bounded)
constexpr int kArWindow = 1024;
constexpr int kResidualHistory = 512;
}

void Restorer::prepare (double sampleRate, int numChannels)
{
    sr = safeSampleRate (sampleRate);
    nch = std::min (numChannels, kMaxChannels);
    P = sr > 64000.0 ? 32 : 24;
    C = std::max (kArWindow, 4 * P);
    S = 64;
    maxLenAbs = std::min (kMaxUnknown, (int) std::ceil (kMaxRepairMs * 1e-3 * sr));
    D = maxLenAbs + P + 8;
    bufLen = C + S + D;
    qLen = S + D + S + 1;

    for (auto& c : chans)
    {
        c.buf.assign ((size_t) bufLen, 0.0f);
        c.outQ.assign ((size_t) qLen, 0.0f);
        c.ef.assign ((size_t) bufLen, 0.0);
        c.eb.assign ((size_t) bufLen, 0.0);
        c.resHist.assign ((size_t) kResidualHistory, 0.0);
        c.ar.prepare (P, kMaxUnknown, kArWindow);
    }
    sortTmp.assign ((size_t) kResidualHistory, 0.0);
    reset();
}

void Restorer::reset()
{
    for (auto& c : chans)
    {
        std::fill (c.buf.begin(), c.buf.end(), 0.0f);
        std::fill (c.outQ.begin(), c.outQ.end(), 0.0f);
        std::fill (c.resHist.begin(), c.resHist.end(), 0.0);
        c.write = C;
        c.qRead = 0;
        c.qWrite = S + D;      // pre-filled with S + D zeros = constant latency
        c.resHistPos = c.resHistFill = 0;
        c.clipUntil = c.clickUntil = 0;
        c.peakHold = 0.0;
    }
    clickCount = clipCount = 0;
}

void Restorer::hermite (float* x, int a, int b, double thr) noexcept
{
    // Smooth arch between the last good sample before a and the first good sample at b,
    // using the slopes just outside the run. The result keeps the sign of the run and never
    // goes below the clip level (a clipped sample was at least that large).
    const double y0 = x[a - 1], y1 = x[b];
    const double m0 = x[a - 1] - x[a - 2], m1 = x[b + 1] - x[b];
    const int len = b - a + 1;
    const double sign = x[a] >= 0.0f ? 1.0 : -1.0;
    for (int i = a; i < b; ++i)
    {
        const double t = (double) (i - a + 1) / len;
        const double t2 = t * t, t3 = t2 * t;
        double v = (2 * t3 - 3 * t2 + 1) * y0 + (t3 - 2 * t2 + t) * m0 * len
                 + (-2 * t3 + 3 * t2) * y1 + (t3 - t2) * m1 * len;
        double mag = std::max (thr, std::min (std::abs (v), 1.5 * thr));
        x[i] = (float) (sign * mag);
    }
}

void Restorer::declip (Channel& c, const Params& p) noexcept
{
    float* x = c.buf.data();
    const int segEnd = C + S, end = bufLen;

    // Clip level: manual, or a slowly decaying peak hold (about 1 dB per second).
    double thr;
    if (p.clipLevelAuto)
    {
        const double decay = std::pow (10.0, -1.0 / 20.0 / sr);
        // Track the newest, not yet repaired samples: repaired peaks exceed the clip level and
        // would otherwise lift the detected level above the plateau.
        for (int i = end - S; i < end; ++i)
            c.peakHold = std::max (c.peakHold * decay, (double) std::abs (x[i]));
        thr = c.peakHold;
    }
    else
        thr = std::pow (10.0, p.clipLevelDb / 20.0);

    if (thr < 1e-4)
        return;

    const double tolLin = std::pow (10.0, -std::max (0.0f, p.clipToleranceDb) / 20.0);
    const double thrLow = thr * tolLin - 1e-7;
    const double flat = thr * (1.0 - tolLin) + 2e-6;   // max step between samples on a plateau
    const int maxLen = std::clamp ((int) std::lround (p.maxClipMs * 1e-3 * sr), 1, maxLenAbs);

    bool arReady = false;
    for (int n = std::max (C, c.clipUntil); n < segEnd; ++n)
    {
        if (std::abs (x[n]) < thrLow)
            continue;
        const bool pos = x[n] > 0.0f;
        int e = n + 1;
        while (e < end - 2 && std::abs (x[e]) >= thrLow && (x[e] > 0.0f) == pos && std::abs (x[e] - x[e - 1]) <= flat)
            ++e;
        const int len = e - n;
        if (len < 2) { continue; }

        if (! arReady)
        {
            // Model from the recent past. Estimating on the clipped signal itself works better
            // than masking the clipped peaks out: an order-24 model absorbs the mild distortion,
            // while holes in the data distort the autocorrelation.
            c.ar.estimate (x + segEnd - kArWindow, nullptr, kArWindow);
            arReady = true;
        }

        const bool fits = len <= maxLen && e + P <= end && n - P >= 0;
        bool ok = fits && c.ar.interpolate (x, n, e);
        if (ok)
        {
            for (int i = n; i < e; ++i)
            {
                double mag = std::abs ((double) x[i]);
                mag = std::clamp (mag, thr, 4.0 * thr);       // consistency with the clipped data
                x[i] = (float) (pos ? mag : -mag);
            }
        }
        else if (e + 2 <= end && n >= 2)
            hermite (x, n, e, thr);

        ++clipCount;
        c.clipUntil = e;
        n = e - 1;
    }
}

void Restorer::declick (Channel& c, const Params& p) noexcept
{
    float* x = c.buf.data();
    const int segEnd = C + S;

    c.ar.estimate (x + segEnd - kArWindow, nullptr, kArWindow);

    // Residuals for the segment and the part of the look-ahead a click may extend into.
    const int r0 = C, r1 = bufLen - P;
    for (int n = r0; n < r1; ++n)
    {
        c.ef[(size_t) n] = c.ar.forwardResidual (x, n);
        c.eb[(size_t) n] = c.ar.backwardResidual (x, n);
    }

    // Robust scale from the recent residual history (median absolute value).
    for (int n = C; n < segEnd; ++n)
    {
        c.resHist[(size_t) c.resHistPos] = std::abs (c.ef[(size_t) n]);
        c.resHistPos = (c.resHistPos + 1) % kResidualHistory;
        c.resHistFill = std::min (kResidualHistory, c.resHistFill + 1);
    }
    if (c.resHistFill < 128)
        return;
    std::copy (c.resHist.begin(), c.resHist.begin() + c.resHistFill, sortTmp.begin());
    std::nth_element (sortTmp.begin(), sortTmp.begin() + c.resHistFill / 2, sortTmp.begin() + c.resHistFill);
    const double sigma = sortTmp[(size_t) (c.resHistFill / 2)] / 0.6745 + 1e-7;

    double k = 12.0 * std::pow (0.25, std::clamp ((double) p.declickSensitivity, 0.0, 1.0));
    int gap = 4;
    switch (p.clickMode)
    {
        case ClickMode::mouth: k *= 0.85; gap = 8; break;
        case ClickMode::click: break;
        case ClickMode::crackle: k *= 0.8; gap = 3; break;
    }
    const double thr = k * sigma;
    const int maxLen = std::clamp ((int) std::lround (p.maxClickMs * 1e-3 * sr), 1, maxLenAbs);

    auto flagged = [&] (int n) { return std::abs (c.ef[(size_t) n]) > thr && std::abs (c.eb[(size_t) n]) > thr; };

    for (int n = std::max (C, c.clickUntil); n < segEnd; ++n)
    {
        if (! flagged (n))
            continue;
        int last = n, m = n + 1;
        while (m < r1 && m - last <= gap && m - n < maxLen + gap)
        {
            if (flagged (m)) last = m;
            ++m;
        }

        // A click ends: shortly after it the residual falls back to its usual level. When it
        // stays high, this is the start of a note or word (for example after silence), which
        // must not be "repaired". The backward residual is used because the forward one still
        // carries the click for P samples.
        // Compare the backward residual (current model) after the event with the one before it.
        auto medianEb = [&] (int t0, int t1) {
            int cnt = 0;
            for (int t = t0; t < t1; ++t)
                sortTmp[(size_t) cnt++] = std::abs (c.ar.backwardResidual (x, t));
            std::nth_element (sortTmp.begin(), sortTmp.begin() + cnt / 2, sortTmp.begin() + cnt);
            return sortTmp[(size_t) (cnt / 2)];
        };
        const int t0 = std::min (r1, last + gap + 1), t1 = std::min (r1, t0 + 64);
        bool onset = false;
        if (t1 - t0 >= 8)
        {
            const double after = medianEb (t0, t1);
            const double before = medianEb (std::max (0, n - P - 70), std::max (1, n - P - 6));
            onset = after > 4.0 * before + 0.05 * thr;
        }

        const int a = std::max (P, n - 2), b = last + 3;
        if (! onset && b - a <= maxLen && b + P <= bufLen)
        {
            if (c.ar.interpolate (x, a, b))
                ++clickCount;
        }
        c.clickUntil = onset ? last + 1 : b;
        n = c.clickUntil - 1;
    }
}

void Restorer::processSegment (Channel& c, const Params& p) noexcept
{
    if (p.declipOn)
        declip (c, p);
    if (p.declickOn)
        declick (c, p);
}

void Restorer::process (float* const* ch, int numCh, int n, const Params& p) noexcept
{
    numCh = std::min (numCh, nch);
    const float head = p.declipOn ? (float) std::pow (10.0, p.declipHeadroomDb / 20.0) : 1.0f;

    for (int ci = 0; ci < numCh; ++ci)
    {
        auto& c = chans[(size_t) ci];
        float* x = ch[ci];
        for (int i = 0; i < n; ++i)
        {
            c.buf[(size_t) c.write++] = x[i];
            if (c.write == bufLen)
            {
                processSegment (c, p);
                for (int j = 0; j < S; ++j)
                {
                    c.outQ[(size_t) c.qWrite] = c.buf[(size_t) (C + j)];
                    c.qWrite = (c.qWrite + 1) % qLen;
                }
                std::memmove (c.buf.data(), c.buf.data() + S, sizeof (float) * (size_t) (bufLen - S));
                std::memmove (c.ef.data(), c.ef.data() + S, sizeof (double) * (size_t) (bufLen - S));
                std::memmove (c.eb.data(), c.eb.data() + S, sizeof (double) * (size_t) (bufLen - S));
                c.write -= S;
                c.clipUntil = std::max (0, c.clipUntil - S);
                c.clickUntil = std::max (0, c.clickUntil - S);
            }
            x[i] = c.outQ[(size_t) c.qRead] * head;
            c.qRead = (c.qRead + 1) % qLen;
        }
    }
}

} // namespace vd
