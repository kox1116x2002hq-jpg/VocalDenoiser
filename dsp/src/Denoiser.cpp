// SPDX-License-Identifier: Proprietary
#include "vd/Modules.h"
#include "vd/Finite.h"

#include <algorithm>
#include <cmath>
#include <thread>

namespace vd {

namespace {
int frameSizeFor (double sr, LatencyMode m)
{
    const int base = m == LatencyMode::low ? 512 : m == LatencyMode::balanced ? 1024 : 2048;
    // Keep the frame length in milliseconds roughly constant across sample rates.
    const double target = base * sr / 48000.0;
    int n = 256;
    while (n * 1.414 < target) n <<= 1;
    return n;
}
}

void Denoiser::prepare (double sampleRate, int numChannels, LatencyMode mode)
{
    sr = safeSampleRate (sampleRate);
    nch = std::min (numChannels, kMaxChannels);
    currentMode = mode;
    N = frameSizeFor (sr, mode);
    H = N / 4;
    K = N / 2 + 1;
    fft.prepare (N);

    // sqrt-Hann analysis and synthesis windows; with 75 % overlap their product sums to 2,
    // compensated in the synthesis scale.
    win.resize ((size_t) N);
    for (int i = 0; i < N; ++i)
        win[(size_t) i] = std::sqrt (0.5 - 0.5 * std::cos (2.0 * kPi * i / N));
    tmp.assign ((size_t) K, 0.0);

    for (auto& c : chans)
    {
        c.in.assign ((size_t) N, 0.0f);
        c.out.assign ((size_t) N, 0.0f);
        c.spec.assign ((size_t) N, {});
        for (auto* v : { &c.power, &c.gainPrev, &c.gammaPrev, &c.gainSm, &c.S, &c.Smin, &c.Stmp, &c.pSpeech, &c.lambda })
            v->assign ((size_t) K, 0.0);
    }

    // Keep any learned profile if the bin count did not change.
    if ((int) learned.size() != K)
    {
        learned.assign ((size_t) K, 0.0);
        learnedFrames.store (0, std::memory_order_release);
    }
    // prepare() runs with processing stopped, but a reader may still be in a snapshot.
    {
        int expected = 0;
        while (! pubLock.compare_exchange_weak (expected, 1, std::memory_order_acquire))
        {
            expected = 0;
            std::this_thread::yield();
        }
        published = learned;
        publishedMode = currentMode;
        publishedFrames = learnedFrames.load (std::memory_order_relaxed);
        pubLock.store (0, std::memory_order_release);
    }
    publishPending.store (false, std::memory_order_relaxed);
    learnedAcc.assign ((size_t) K, 0.0);
    minWin = std::max (8, (int) std::lround (1.0 * sr / H));   // ~1 s minimum-tracking window
    reset();
}

void Denoiser::reset()
{
    for (auto& c : chans)
    {
        std::fill (c.in.begin(), c.in.end(), 0.0f);
        std::fill (c.out.begin(), c.out.end(), 0.0f);
        std::fill (c.gainPrev.begin(), c.gainPrev.end(), 1.0);
        std::fill (c.gammaPrev.begin(), c.gammaPrev.end(), 1.0);
        std::fill (c.gainSm.begin(), c.gainSm.end(), 1.0);
        std::fill (c.S.begin(), c.S.end(), 0.0);
        std::fill (c.Smin.begin(), c.Smin.end(), 0.0);
        std::fill (c.Stmp.begin(), c.Stmp.end(), 0.0);
        std::fill (c.pSpeech.begin(), c.pSpeech.end(), 0.0);
        std::fill (c.lambda.begin(), c.lambda.end(), 0.0);
    }
    pos = hopCounter = frameCount = 0;
    accFrames = 0;
    wasLearning = false;
}

void Denoiser::setLearnedProfile (const std::vector<double>& profile, int frames)
{
    if ((int) profile.size() != K)
        return;
    for (double v : profile)
        if (! isFiniteBits (v) || v < 0.0)
            return;
    learned = profile;
    learnedFrames.store (std::max (0, frames), std::memory_order_release);
    publishPending.store (true, std::memory_order_relaxed);
    tryPublish();
}

void Denoiser::tryPublish() noexcept
{
    // Audio thread: never waits. If a reader is copying, try again on the next frame.
    if (! publishPending.load (std::memory_order_relaxed))
        return;
    int expected = 0;
    if (! pubLock.compare_exchange_strong (expected, 1, std::memory_order_acquire))
        return;
    if (published.size() == learned.size())   // sized in prepare(): no allocation here
    {
        std::copy (learned.begin(), learned.end(), published.begin());
        publishedMode = currentMode;
        publishedFrames = learnedFrames.load (std::memory_order_relaxed);
    }
    pubLock.store (0, std::memory_order_release);
    publishPending.store (false, std::memory_order_relaxed);
}

bool Denoiser::snapshotLearnedProfile (std::vector<double>& out, LatencyMode& modeOut) const
{
    // Reserve outside the lock so the audio thread is never kept waiting by an allocation.
    out.reserve (published.capacity());
    int expected = 0;
    while (! pubLock.compare_exchange_weak (expected, 2, std::memory_order_acquire))
    {
        expected = 0;
        std::this_thread::yield();
    }
    const bool has = publishedFrames > 0;
    if (has)
    {
        out.resize (published.size());   // capacity reserved above unless prepare() raced us
        std::copy (published.begin(), published.end(), out.begin());
        modeOut = publishedMode;
    }
    pubLock.store (0, std::memory_order_release);
    if (! has)
        out.clear();
    return has;
}

void Denoiser::copyNoiseEstimate (std::vector<double>& out) const
{
    out.assign ((size_t) K, 0.0);
    for (int c = 0; c < nch; ++c)
        for (int k = 0; k < K; ++k)
            out[(size_t) k] += chans[(size_t) c].lambda[(size_t) k] / nch;
}

void Denoiser::processFrame (int numCh, const Params& p) noexcept
{
    // 1. Analysis.
    for (int c = 0; c < numCh; ++c)
    {
        auto& ch = chans[(size_t) c];
        for (int i = 0; i < N; ++i)
            ch.spec[(size_t) i] = { ch.in[(size_t) ((pos + i) % N)] * win[(size_t) i], 0.0 };
        fft.forward (ch.spec.data());
        for (int k = 0; k < K; ++k)
            ch.power[(size_t) k] = std::norm (ch.spec[(size_t) k]);
    }

    // 2. Stereo link: estimation runs on a blend of each channel's power and the channel mean.
    const double link = numCh > 1 ? std::clamp ((double) p.stereoLink, 0.0, 1.0) : 0.0;
    if (link > 0.0)
    {
        for (int k = 0; k < K; ++k)
        {
            double m = 0.0;
            for (int c = 0; c < numCh; ++c) m += chans[(size_t) c].power[(size_t) k];
            tmp[(size_t) k] = m / numCh;
        }
    }

    // 3. Learn: accumulate the mean noise power while the Learn switch is held.
    if (p.learn)
    {
        if (! wasLearning) { std::fill (learnedAcc.begin(), learnedAcc.end(), 0.0); accFrames = 0; }
        for (int k = 0; k < K; ++k)
        {
            double m = 0.0;
            for (int c = 0; c < numCh; ++c) m += chans[(size_t) c].power[(size_t) k];
            learnedAcc[(size_t) k] += m / numCh;
        }
        ++accFrames;
    }
    else if (wasLearning && accFrames > 0)
    {
        for (int k = 0; k < K; ++k)
            learned[(size_t) k] = learnedAcc[(size_t) k] / accFrames;
        learnedFrames.store (accFrames, std::memory_order_release);
        publishPending.store (true, std::memory_order_relaxed);
    }
    wasLearning = p.learn;
    tryPublish();

    const bool useLearned = p.noiseEstimation == NoiseEstimation::learned && learnedFrames.load (std::memory_order_relaxed) > 0;
    const double hopSec = (double) H / sr;
    const double atk = 1.0 - std::exp (-hopSec / (std::max (1.0f, p.attackMs) * 1e-3));
    const double rel = 1.0 - std::exp (-hopSec / (std::max (5.0f, p.releaseMs) * 1e-3));
    const double floorG = std::pow (10.0, -std::max (0.0f, p.reductionDb) / 20.0);
    const double over = std::pow (10.0, p.sensitivityDb / 10.0);
    const double smooth = std::clamp ((double) p.smoothing, 0.0, 1.0);
    const double alphaDD = 0.90 + 0.08 * smooth;
    const double fSmooth = 0.25 * smooth;
    const double binHz = sr / N;
    // The range ends (20 Hz and 20 kHz) mean "no limit": everything down to DC and up to
    // Nyquist is processed, so noise above 20 kHz at 44.1-192 kHz is not left untouched.
    const int kLo = p.bandLowHz <= 20.5f ? 0 : std::max (0, (int) std::floor (p.bandLowHz / binHz));
    const int kHi = p.bandHighHz >= 19999.0f ? K - 1 : std::min (K - 1, (int) std::ceil (p.bandHighHz / binHz));
    const bool newWindow = (frameCount % minWin) == 0;
    ++frameCount;

    for (int c = 0; c < numCh; ++c)
    {
        auto& ch = chans[(size_t) c];

        // 4. Noise tracking (MCRA style minimum statistics with speech-presence weighting).
        for (int k = 0; k < K; ++k)
        {
            const double pw = link > 0.0 ? link * tmp[(size_t) k] + (1.0 - link) * ch.power[(size_t) k] : ch.power[(size_t) k];
            const double pf = k > 0 && k < K - 1
                ? 0.25 * (link > 0.0 ? link * tmp[(size_t) k - 1] + (1 - link) * ch.power[(size_t) k - 1] : ch.power[(size_t) k - 1])
                  + 0.5 * pw
                  + 0.25 * (link > 0.0 ? link * tmp[(size_t) k + 1] + (1 - link) * ch.power[(size_t) k + 1] : ch.power[(size_t) k + 1])
                : pw;

            if (frameCount <= N / H)   // until the first full frame, just initialise
            {
                ch.S[(size_t) k] = ch.Smin[(size_t) k] = ch.Stmp[(size_t) k] = ch.lambda[(size_t) k] = pf;
            }
            ch.S[(size_t) k] = 0.8 * ch.S[(size_t) k] + 0.2 * pf;
            if (newWindow && frameCount > 1)
            {
                ch.Smin[(size_t) k] = std::min (ch.Stmp[(size_t) k], ch.S[(size_t) k]);
                ch.Stmp[(size_t) k] = ch.S[(size_t) k];
            }
            else
            {
                ch.Smin[(size_t) k] = std::min (ch.Smin[(size_t) k], ch.S[(size_t) k]);
                ch.Stmp[(size_t) k] = std::min (ch.Stmp[(size_t) k], ch.S[(size_t) k]);
            }
            // Speech presence: smoothed power well above the current noise estimate (6 dB).
            const double present = ch.S[(size_t) k] > 4.0 * ch.lambda[(size_t) k] + 1e-20 ? 1.0 : 0.0;
            ch.pSpeech[(size_t) k] = 0.2 * ch.pSpeech[(size_t) k] + 0.8 * present;
            const double ad = 0.95 + 0.05 * ch.pSpeech[(size_t) k];
            ch.lambda[(size_t) k] = ad * ch.lambda[(size_t) k] + (1.0 - ad) * pw;
            // The noise level is kept above half the tracked minimum of the smoothed power, so a
            // rise of the noise floor is followed within one window even while "speech" is on.
            // Half the minimum: a held note longer than the window is not mistaken for noise.
            ch.lambda[(size_t) k] = std::max (ch.lambda[(size_t) k], 0.5 * ch.Smin[(size_t) k]);

            // 5. Wiener gain with decision-directed a-priori SNR.
            const double noise = (useLearned ? learned[(size_t) k] : ch.lambda[(size_t) k]) * over + 1e-20;
            const double gamma = pw / noise;
            const double xi = std::max (alphaDD * ch.gainPrev[(size_t) k] * ch.gainPrev[(size_t) k] * ch.gammaPrev[(size_t) k]
                                            + (1.0 - alphaDD) * std::max (gamma - 1.0, 0.0),
                                        0.003);
            const double g = xi / (1.0 + xi);
            ch.gainPrev[(size_t) k] = g;
            ch.gammaPrev[(size_t) k] = std::min (gamma, 1e6);
            // Gains open fast (Attack) only where speech is likely; elsewhere random noise
            // peaks would keep the gain open, so they follow at the slow Release rate.
            const double target = g;
            const double ps = ch.pSpeech[(size_t) k];
            const double coef = target > ch.gainSm[(size_t) k] ? ps * atk + (1.0 - ps) * rel : rel;
            ch.gainSm[(size_t) k] += coef * (target - ch.gainSm[(size_t) k]);
        }

        // 6. Frequency smoothing of the gain, floor, band limits, apply.
        double prev = ch.gainSm[0];
        for (int k = 0; k < K; ++k)
        {
            const double cur = ch.gainSm[(size_t) k];
            const double next = k + 1 < K ? ch.gainSm[(size_t) k + 1] : cur;
            double g = fSmooth * prev + (1.0 - 2.0 * fSmooth) * cur + fSmooth * next;
            prev = cur;
            g = std::max (g, floorG);
            if (k < kLo || k > kHi)
                g = 1.0;
            ch.spec[(size_t) k] *= g;
            if (k > 0 && k < K - 1)
                ch.spec[(size_t) (N - k)] = std::conj (ch.spec[(size_t) k]);
        }

        // 7. Synthesis and overlap-add into the output ring (positions pos .. pos+N-1).
        fft.inverse (ch.spec.data());
        const double scale = 0.5;   // periodic Hann (= sqrt-Hann squared) sums to 2 at 75 % overlap
        for (int i = 0; i < N; ++i)
            ch.out[(size_t) ((pos + i) % N)] += (float) (ch.spec[(size_t) i].real() * win[(size_t) i] * scale);
    }
}

void Denoiser::process (float* const* ch, int numCh, int n, const Params& p) noexcept
{
    numCh = std::min (numCh, nch);
    for (int i = 0; i < n; ++i)
    {
        for (int c = 0; c < numCh; ++c)
        {
            auto& st = chans[(size_t) c];
            const float x = ch[c][i];
            ch[c][i] = st.out[(size_t) pos];
            st.out[(size_t) pos] = 0.0f;
            st.in[(size_t) pos] = x;
        }
        pos = (pos + 1) % N;
        if (++hopCounter == H)
        {
            hopCounter = 0;
            processFrame (numCh, p);
        }
    }
}

} // namespace vd
