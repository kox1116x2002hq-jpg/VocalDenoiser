// SPDX-License-Identifier: Proprietary
// Unit tests for the DSP library. Self-contained (no test framework needed): returns non-zero
// on failure and prints one line per check.
#include "vd/Ar.h"
#include "vd/Engine.h"
#include "vd/Fft.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

int failures = 0;

void check (bool ok, const std::string& name, double value = 0.0)
{
    std::printf ("[%s] %s (%.3f)\n", ok ? "PASS" : "FAIL", name.c_str(), value);
    if (! ok) ++failures;
}

double db (double v) { return 20.0 * std::log10 (std::max (v, 1e-15)); }

double rms (const std::vector<float>& x, size_t a, size_t b)
{
    double s = 0.0;
    for (size_t i = a; i < b; ++i) s += (double) x[i] * x[i];
    return std::sqrt (s / std::max<size_t> (1, b - a));
}

// Level of frequency f in x[a..b) by correlation with a complex exponential.
double toneLevel (const std::vector<float>& x, size_t a, size_t b, double f, double sr)
{
    double re = 0.0, im = 0.0;
    for (size_t i = a; i < b; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * vd::kPi * (i - a) / (b - a));
        re += w * x[i] * std::cos (2.0 * vd::kPi * f * i / sr);
        im += w * x[i] * std::sin (2.0 * vd::kPi * f * i / sr);
    }
    return 2.0 * std::sqrt (re * re + im * im) / ((b - a) * 0.5);
}

std::vector<float> runEngine (const vd::Params& p, const std::vector<std::vector<float>>& in, double sr,
                              int block, int* latencyOut = nullptr, vd::Engine* engOut = nullptr)
{
    vd::Engine local;
    vd::Engine& eng = engOut ? *engOut : local;
    eng.setParams (p);
    eng.prepare (sr, block, (int) in.size());
    auto buf = in;
    const int n = (int) buf[0].size();
    for (int s = 0; s < n; s += block)
    {
        float* ptr[2] = { buf[0].data() + s, buf.size() > 1 ? buf[1].data() + s : nullptr };
        eng.process (ptr, (int) buf.size(), std::min (block, n - s));
    }
    if (latencyOut) *latencyOut = eng.latencySamples();
    return buf[0];
}

// Runs the engine block by block, calling change(blockStartSample, params) before each block.
std::vector<float> runEngineWith (vd::Params p, const std::vector<float>& in, double sr, int block,
                                  const std::function<void (int, vd::Params&)>& change)
{
    vd::Engine eng;
    eng.setParams (p);
    eng.prepare (sr, block, 1);
    auto buf = in;
    const int n = (int) buf.size();
    for (int s = 0; s < n; s += block)
    {
        change (s, p);
        eng.setParams (p);
        float* ptr[1] = { buf.data() + s };
        eng.process (ptr, 1, std::min (block, n - s));
    }
    return buf;
}

double maxStep (const std::vector<float>& x, size_t a = 1, size_t b = 0)
{
    if (b == 0) b = x.size();
    double m = 0.0;
    for (size_t i = std::max<size_t> (a, 1); i < b; ++i)
        m = std::max (m, (double) std::abs (x[i] - x[i - 1]));
    return m;
}

bool allFinite (const std::vector<float>& x)
{
    for (float v : x) if (! std::isfinite (v)) return false;
    return true;
}

// Dense reference LSAR solve (the v0.1 method), for checking the banded solver.
void lsarDense (std::vector<float>& x, const double* c, int P, int a, int b)
{
    const int m = b - a;
    std::vector<double> rc ((size_t) P + 1);
    for (int d = 0; d <= P; ++d)
    {
        double s = 0.0;
        for (int k = 0; k + d <= P; ++k) s += c[k] * c[k + d];
        rc[(size_t) d] = s;
    }
    auto R = [&] (int d) { d = std::abs (d); return d <= P ? rc[(size_t) d] : 0.0; };
    std::vector<double> A ((size_t) m * m), r ((size_t) m);
    for (int i = 0; i < m; ++i)
    {
        double s = 0.0;
        const int gi = a + i;
        for (int j = gi - P; j < a; ++j) s += R (gi - j) * x[(size_t) j];
        for (int j = b; j <= gi + P; ++j) s += R (gi - j) * x[(size_t) j];
        r[(size_t) i] = -s;
        for (int j = 0; j < m; ++j) A[(size_t) i * m + j] = R (i - j);
        A[(size_t) i * m + i] += 1e-9 * rc[0] + 1e-15;
    }
    for (int j = 0; j < m; ++j)
    {
        double d = A[(size_t) j * m + j];
        for (int k = 0; k < j; ++k) d -= A[(size_t) j * m + k] * A[(size_t) j * m + k];
        d = std::sqrt (d);
        A[(size_t) j * m + j] = d;
        for (int i = j + 1; i < m; ++i)
        {
            double s = A[(size_t) i * m + j];
            for (int k = 0; k < j; ++k) s -= A[(size_t) i * m + k] * A[(size_t) j * m + k];
            A[(size_t) i * m + j] = s / d;
        }
    }
    for (int i = 0; i < m; ++i)
    {
        double s = r[(size_t) i];
        for (int k = 0; k < i; ++k) s -= A[(size_t) i * m + k] * r[(size_t) k];
        r[(size_t) i] = s / A[(size_t) i * m + i];
    }
    for (int i = m - 1; i >= 0; --i)
    {
        double s = r[(size_t) i];
        for (int k = i + 1; k < m; ++k) s -= A[(size_t) k * m + i] * r[(size_t) k];
        r[(size_t) i] = s / A[(size_t) i * m + i];
    }
    for (int i = 0; i < m; ++i) x[(size_t) (a + i)] = (float) r[(size_t) i];
}

vd::Params allOff()
{
    vd::Params p;
    p.lowCutOn = false;
    p.plosiveAmountDb = 0.0f;
    return p;
}

} // namespace

int main()
{
    const double sr = 48000.0;
    std::mt19937 rng (1234);
    std::normal_distribution<double> gauss (0.0, 1.0);

    // FFT round trip.
    {
        vd::Fft f; f.prepare (1024);
        std::vector<std::complex<double>> d (1024), o;
        for (auto& v : d) v = { gauss (rng), 0.0 };
        o = d;
        f.forward (d.data()); f.inverse (d.data());
        double e = 0.0;
        for (size_t i = 0; i < d.size(); ++i) e = std::max (e, std::abs (d[i] - o[i]));
        check (e < 1e-10, "FFT forward/inverse round trip", db (e));
    }

    // Peaking cut depth.
    {
        const auto c = vd::BiquadCoeffs::peaking (sr, 50.0, 30.0, -30.0);
        check (std::abs (db (c.magnitudeAt (sr, 50.0)) + 30.0) < 0.05, "Peaking cut is -30 dB at centre", db (c.magnitudeAt (sr, 50.0)));
        check (std::abs (db (c.magnitudeAt (sr, 1000.0))) < 0.05, "Peaking cut leaves 1 kHz untouched", db (c.magnitudeAt (sr, 1000.0)));
    }

    // LSAR interpolation of a gap in a two-tone signal.
    {
        std::vector<float> x (2048);
        for (size_t i = 0; i < x.size(); ++i)
            x[i] = (float) (0.5 * std::sin (2 * vd::kPi * 330 * i / sr) + 0.2 * std::sin (2 * vd::kPi * 1250 * i / sr));
        auto orig = x;
        vd::ArModel ar; ar.prepare (24, 512, 1024);
        ar.estimate (x.data(), nullptr, 1024);
        for (int i = 1200; i < 1248; ++i) x[(size_t) i] = 0.0f;
        ar.interpolate (x.data(), 1200, 1248);
        double e = 0.0, r = 0.0;
        for (int i = 1200; i < 1248; ++i) { e += std::pow (x[(size_t) i] - orig[(size_t) i], 2); r += std::pow (orig[(size_t) i], 2); }
        check (db (std::sqrt (e / r)) < -40.0, "LSAR rebuilds a 1 ms gap (error vs signal, dB)", db (std::sqrt (e / r)));
    }

    const int n = (int) (2.0 * sr);
    std::vector<float> noise ((size_t) n);
    for (auto& v : noise) v = (float) (0.1 * gauss (rng));

    // Null test: everything off is an exact pass-through with zero latency.
    {
        int lat = -1;
        auto y = runEngine (allOff(), { noise }, sr, 256, &lat);
        double e = 0.0;
        for (int i = 0; i < n; ++i) e = std::max (e, (double) std::abs (y[(size_t) i] - noise[(size_t) i]));
        check (lat == 0 && e == 0.0, "All modules off: bit-exact pass-through", e);
    }

    // STFT perfect reconstruction: denoise on with 0 dB reduction = pure delay of N samples.
    for (auto mode : { vd::LatencyMode::low, vd::LatencyMode::balanced, vd::LatencyMode::quality })
    {
        auto p = allOff();
        p.denoiseOn = true; p.reductionDb = 0.0f; p.latencyMode = mode;
        int lat = 0;
        auto y = runEngine (p, { noise }, sr, 300, &lat);
        double e = 0.0;
        for (int i = lat + 4096; i < n; ++i) e = std::max (e, (double) std::abs (y[(size_t) i] - noise[(size_t) (i - lat)]));
        check (db (e) < -100.0, "STFT reconstruction error with latency " + std::to_string (lat) + " samples (dB)", db (e));
    }

    // Restorer: reported latency is exact and clean audio passes through untouched.
    {
        std::vector<float> s ((size_t) n);
        for (int i = 0; i < n; ++i) s[(size_t) i] = (float) (0.3 * std::sin (2 * vd::kPi * 220 * i / sr) + 0.1 * std::sin (2 * vd::kPi * 3100 * i / sr));
        auto p = allOff();
        p.declickOn = true;
        vd::Engine eng;
        int lat = 0;
        auto y = runEngine (p, { s }, sr, 128, &lat, &eng);
        double e = 0.0;
        for (int i = lat + 2048; i < n; ++i) e = std::max (e, (double) std::abs (y[(size_t) i] - s[(size_t) (i - lat)]));
        check (db (e) < -100.0 && eng.restorer().repairedClicks() == 0,
               "Declick on clean tones: no repairs, output = delayed input (latency " + std::to_string (lat) + ")", db (e));
    }

    // Declick: 20 impulses on a tone are found and removed.
    {
        std::vector<float> s ((size_t) n), clean;
        for (int i = 0; i < n; ++i) s[(size_t) i] = (float) (0.3 * std::sin (2 * vd::kPi * 220 * i / sr));
        clean = s;
        for (int k = 0; k < 20; ++k)
        {
            const int at = 4800 + k * 4400;
            s[(size_t) at] += 0.5f; s[(size_t) at + 1] -= 0.4f; s[(size_t) at + 2] += 0.2f;
        }
        auto p = allOff();
        p.declickOn = true; p.clickMode = vd::ClickMode::click;
        vd::Engine eng;
        int lat = 0;
        auto y = runEngine (p, { s }, sr, 512, &lat, &eng);
        double before = 0.0, after = 0.0;
        for (int i = 4800; i < n - lat; ++i)
        {
            before = std::max (before, (double) std::abs (s[(size_t) i] - clean[(size_t) i]));
            after = std::max (after, (double) std::abs (y[(size_t) (i + lat)] - clean[(size_t) i]));
        }
        std::printf ("    declick: %d repairs\n", eng.restorer().repairedClicks());
        check (eng.restorer().repairedClicks() >= 20 && db (after) < db (before) - 20.0,
               "Declick removes 20 clicks (worst residual error, dB)", db (after));
    }

    // Declip: a tone clipped at -6 dBFS (short runs) gets its harmonics reduced.
    {
        std::vector<float> s ((size_t) n);
        const double thr = std::pow (10.0, -6.0 / 20.0);
        for (int i = 0; i < n; ++i)
        {
            const double v = 0.56 * std::sin (2 * vd::kPi * 220 * i / sr);
            s[(size_t) i] = (float) std::clamp (v, -thr, thr);
        }
        auto p = allOff();
        p.declipOn = true; p.declipHeadroomDb = 0.0f;
        vd::Engine eng;
        int lat = 0;
        auto y = runEngine (p, { s }, sr, 512, &lat, &eng);
        const double h3in = toneLevel (s, 24000, 72000, 660, sr) / toneLevel (s, 24000, 72000, 220, sr);
        const double h3out = toneLevel (y, 24000 + lat, 72000 + lat, 660, sr) / toneLevel (y, 24000 + lat, 72000 + lat, 220, sr);
        std::printf ("    declip: clips repaired %d, 3rd harmonic before %.1f dB\n", eng.restorer().repairedClips(), db (h3in));
        check (db (h3out) < db (h3in) - 10.0, "Declip lowers the 3rd harmonic of a clipped tone by >10 dB (new level dB)", db (h3out));
    }

    // Hum: 50 Hz family reduced >= 30 dB; a 1 kHz tone changes < 0.5 dB.
    {
        std::vector<float> s ((size_t) n);
        for (int i = 0; i < n; ++i)
            s[(size_t) i] = (float) (0.3 * std::sin (2 * vd::kPi * 50 * i / sr) + 0.15 * std::sin (2 * vd::kPi * 100 * i / sr)
                                     + 0.1 * std::sin (2 * vd::kPi * 150 * i / sr) + 0.1 * std::sin (2 * vd::kPi * 1000 * i / sr));
        auto p = allOff();
        p.humOn = true; p.humBase = vd::HumBase::hz50;
        auto y = runEngine (p, { s }, sr, 256);
        const double r50 = db (toneLevel (y, 48000, 96000, 50, sr) / toneLevel (s, 48000, 96000, 50, sr));
        const double r1k = db (toneLevel (y, 48000, 96000, 1000, sr) / toneLevel (s, 48000, 96000, 1000, sr));
        check (r50 < -29.0, "Hum 50 Hz reduction (dB)", r50);
        check (std::abs (r1k) < 0.5, "Hum filter leaves 1 kHz within 0.5 dB", r1k);

        p.humBase = vd::HumBase::autoDetect;
        vd::Engine eng;
        runEngine (p, { s }, sr, 256, nullptr, &eng);
        check (eng.hum().detectedBaseHz() == 50.0, "Hum auto-detects 50 Hz", eng.hum().detectedBaseHz());
    }

    // Feedback: a 2.5 kHz tone that appears after 0.5 s is notched by >= 15 dB within 0.3 s.
    {
        std::vector<float> s ((size_t) n);
        for (int i = 0; i < n; ++i)
            s[(size_t) i] = (float) (0.02 * gauss (rng) + (i > sr / 2 ? 0.2 * std::sin (2 * vd::kPi * 2500 * i / sr) : 0.0));
        auto p = allOff();
        p.feedbackOn = true;
        auto y = runEngine (p, { s }, sr, 256);
        const size_t a = (size_t) (0.8 * sr), b = (size_t) (1.3 * sr);
        const double r = db (toneLevel (y, a, b, 2500, sr) / toneLevel (s, a, b, 2500, sr));
        check (r < -15.0, "Feedback tone reduction 0.3-0.8 s after onset (dB)", r);
    }

    // Block-size independence and zero-length blocks.
    {
        auto p = vd::Params();
        p.denoiseOn = true; p.declickOn = true; p.humOn = true; p.feedbackOn = true; p.declipOn = true;
        auto a = runEngine (p, { noise }, sr, 64);
        auto b = runEngine (p, { noise }, sr, 517);
        double e = 0.0;
        for (int i = 0; i < n; ++i) e = std::max (e, (double) std::abs (a[(size_t) i] - b[(size_t) i]));
        check (e < 1e-6, "Output does not depend on host block size", e);

        vd::Engine eng; eng.setParams (p); eng.prepare (sr, 512, 2);
        float* z[2] = { nullptr, nullptr };
        eng.process (z, 2, 0);
        check (true, "Zero-length block accepted");
    }

    // Silence stays silence and nothing produces NaN.
    {
        auto p = vd::Params();
        p.denoiseOn = true; p.declickOn = true; p.humOn = true; p.feedbackOn = true; p.declipOn = true;
        std::vector<float> z ((size_t) n, 0.0f);
        auto y = runEngine (p, { z, z }, sr, 512);
        bool ok = true;
        for (float v : y) ok = ok && std::isfinite (v) && std::abs (v) < 1e-12f;
        check (ok, "Silence in, silence out, all modules on");
    }

    // Broadband: white noise under a tone is reduced by ~reduction while the tone stays.
    {
        std::vector<float> s ((size_t) n), nz ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            nz[(size_t) i] = (float) (0.01 * gauss (rng));
            s[(size_t) i] = nz[(size_t) i] + (i > n / 2 ? (float) (0.2 * std::sin (2 * vd::kPi * 440 * i / sr)) : 0.0f);
        }
        auto p = allOff();
        p.denoiseOn = true; p.reductionDb = 12.0f;
        int lat = 0;
        auto y = runEngine (p, { s }, sr, 256, &lat);
        const double noiseDrop = db (rms (y, (size_t) (0.6 * sr) + lat, (size_t) (0.95 * sr) + lat) / rms (s, (size_t) (0.6 * sr), (size_t) (0.95 * sr)));
        const double tone = db (toneLevel (y, (size_t) (1.3 * sr) + lat, (size_t) (1.9 * sr) + lat, 440, sr)
                                / toneLevel (s, (size_t) (1.3 * sr), (size_t) (1.9 * sr), 440, sr));
        check (noiseDrop < -9.0, "Denoise lowers steady white noise (dB)", noiseDrop);
        check (std::abs (tone) < 1.0, "Denoise keeps a strong tone within 1 dB", tone);
    }


    // ---------------------------------------------------------------- v0.1.1 regression tests

    // Banded LSAR gives the same answer as the dense v0.1 solver, and the worst case
    // (512 unknowns) is fast enough for the audio thread.
    {
        const int P = 24, len = 4096, a = 1800, b = a + 512;
        std::vector<float> x ((size_t) len);
        double s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < len; ++i)
        {
            const double e = gauss (rng);
            const double v = 1.6 * s1 - 0.8 * s2 + e;   // resonant AR(2) "voice-like" signal
            s2 = s1; s1 = v;
            x[(size_t) i] = (float) (0.05 * v + 0.2 * std::sin (2 * vd::kPi * 220 * i / sr));
        }
        vd::ArModel ar;
        ar.prepare (P, 512, 1024);
        ar.estimate (x.data() + 512, nullptr, 1024);
        auto ref = x, fast = x;
        lsarDense (ref, ar.coeffs(), P, a, b);
        const bool ok = ar.interpolate (fast.data(), a, b);
        double e = 0.0, r = 0.0;
        for (int i = a; i < b; ++i) { e += std::pow (fast[(size_t) i] - ref[(size_t) i], 2); r += std::pow (ref[(size_t) i], 2); }
        check (ok && db (std::sqrt (e / r)) < -80.0, "Banded LSAR equals dense solver, 512-sample gap (dB)", db (std::sqrt (e / r)));

        const int reps = 50;
        const auto t0 = std::chrono::steady_clock::now();
        for (int k = 0; k < reps; ++k) { auto y = x; ar.interpolate (y.data(), a, b); }
        const double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count() / reps;
        const auto t1 = std::chrono::steady_clock::now();
        { auto y = x; lsarDense (y, ar.coeffs(), P, a, b); }
        const double msDense = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t1).count();
        std::printf ("    LSAR 512 unknowns: banded %.3f ms, dense %.3f ms\n", ms, msDense);
        check (ms < msDense / 10.0, "Banded LSAR at least 10x faster than dense (ms per solve)", ms);
    }

    // AR estimation never produces an unstable or NaN model; bad input keeps the old model.
    {
        vd::ArModel ar;
        ar.prepare (24, 512, 1024);
        std::vector<float> x (1024);
        for (int i = 0; i < 1024; ++i) x[(size_t) i] = (float) (0.3 * std::sin (2 * vd::kPi * 440 * i / sr) + 0.01 * gauss (rng));
        const bool first = ar.estimate (x.data(), nullptr, 1024);
        std::vector<double> before (ar.coeffs(), ar.coeffs() + 25);
        auto bad = x; bad[500] = std::nanf ("");
        const bool r1 = ar.estimate (bad.data(), nullptr, 1024);
        bad[500] = INFINITY;
        const bool r2 = ar.estimate (bad.data(), nullptr, 1024);
        bool same = true;
        for (int k = 0; k <= 24; ++k) same = same && ar.coeffs()[k] == before[(size_t) k];
        check (first && ! r1 && ! r2 && same, "AR estimate rejects NaN / Inf input and keeps the previous model");

        // Degenerate signals: DC, Nyquist square wave, single impulse.
        bool finiteAll = true;
        for (int kind = 0; kind < 3; ++kind)
        {
            for (int i = 0; i < 1024; ++i)
                x[(size_t) i] = kind == 0 ? 0.5f : kind == 1 ? (i % 2 ? 0.5f : -0.5f) : (i == 512 ? 1.0f : 0.0f);
            ar.estimate (x.data(), nullptr, 1024);
            for (int k = 0; k <= 24; ++k) finiteAll = finiteAll && std::isfinite (ar.coeffs()[k]);
            auto y = x;
            if (ar.interpolate (y.data(), 400, 600))
                for (int i = 400; i < 600; ++i) finiteAll = finiteAll && std::isfinite (y[(size_t) i]);
        }
        check (finiteAll, "AR model and LSAR stay finite on DC, Nyquist and impulse input");
    }

    // NaN / Inf in the input never sticks: the output stays finite and the signal comes back.
    {
        const int len = (int) (2.0 * sr);
        std::vector<float> s ((size_t) len);
        for (int i = 0; i < len; ++i) s[(size_t) i] = (float) (0.2 * std::sin (2 * vd::kPi * 440 * i / sr));
        s[(size_t) (0.5 * sr)] = std::nanf ("");
        s[(size_t) (0.5 * sr) + 7] = INFINITY;
        s[(size_t) (0.6 * sr)] = -INFINITY;
        auto p = vd::Params();
        p.denoiseOn = p.declickOn = p.declipOn = p.humOn = p.feedbackOn = true;
        p.plosiveAmountDb = 9.0f;
        auto clean = s;
        clean[(size_t) (0.5 * sr)] = clean[(size_t) (0.5 * sr) + 7] = clean[(size_t) (0.6 * sr)] = 0.0f;
        auto y = runEngineWith (p, s, sr, 256, [] (int, vd::Params&) {});
        auto yc = runEngineWith (p, clean, sr, 256, [] (int, vd::Params&) {});
        const double tail = db (rms (y, (size_t) (1.5 * sr), (size_t) len) / rms (yc, (size_t) (1.5 * sr), (size_t) len));
        check (allFinite (y) && std::abs (tail) < 1.0,
               "NaN / Inf input: output finite and the tail matches a clean run (dB)", tail);
    }

    // Switching the denoiser / restorer on and off during playback does not click.
    {
        const int len = (int) (3.0 * sr);
        std::vector<float> s ((size_t) len);
        for (int i = 0; i < len; ++i) s[(size_t) i] = (float) (0.3 * std::sin (2 * vd::kPi * 440 * i / sr));
        const double toneStep = maxStep (s);
        for (int mode = 0; mode < 3; ++mode)
        {
            auto p = allOff();
            p.delta = mode == 2;
            auto y = runEngineWith (p, s, sr, 256, [&] (int t, vd::Params& q) {
                const bool on = (t / (int) (0.5 * sr)) % 2 == 1;   // toggles every 0.5 s
                if (mode == 1) q.declickOn = on; else q.denoiseOn = on;
            });
            const double st = maxStep (y, (size_t) (0.1 * sr));
            const char* what = mode == 0 ? "denoise" : mode == 1 ? "declick" : "denoise in Delta";
            check (allFinite (y) && st <= 1.2 * toneStep,
                   std::string ("Toggling ") + what + " every 0.5 s: no step larger than the tone's own (max step)", st);
        }
    }

    // Hum auto mode: the switch from "both families" to 60 Hz does not click.
    {
        const int len = (int) (1.0 * sr);
        std::vector<float> s ((size_t) len);
        for (int i = 0; i < len; ++i)
            s[(size_t) i] = (float) (0.2 * std::sin (2 * vd::kPi * 60 * i / sr) + 0.05 * std::sin (2 * vd::kPi * 180 * i / sr)
                                     + 0.1 * std::sin (2 * vd::kPi * 1000 * i / sr));
        auto p = allOff();
        p.humOn = true; p.humBase = vd::HumBase::autoDetect;
        vd::Engine eng;
        eng.setParams (p);
        eng.prepare (sr, 256, 1);
        auto y = s;
        for (int t = 0; t < len; t += 256) { float* ptr[1] = { y.data() + t }; eng.process (ptr, 1, std::min (256, len - t)); }
        // Steady-state step size of the filtered signal (after the switch has settled).
        const double ref = maxStep (y, (size_t) (0.7 * sr));
        const double st = maxStep (y, (size_t) (0.1 * sr), (size_t) (0.6 * sr));
        check (eng.hum().detectedBaseHz() == 60.0 && st <= 1.3 * ref, "Hum auto 50+60 -> 60 Hz switch is smooth (max step vs steady state)", st / ref);
    }

    // Plosive Amount pulled to 0 while reducing: the gain glides back instead of jumping.
    {
        const int len = (int) (1.0 * sr);
        std::vector<float> s ((size_t) len);
        for (int i = 0; i < len; ++i) s[(size_t) i] = (float) (0.5 * std::sin (2 * vd::kPi * 60 * i / sr));
        auto p = allOff();
        p.plosiveAmountDb = 18.0f; p.plosiveThresholdDb = -40.0f;
        auto y = runEngineWith (p, s, sr, 256, [&] (int t, vd::Params& q) { if (t >= (int) (0.5 * sr)) q.plosiveAmountDb = 0.0f; });
        const double st = maxStep (y, (size_t) (0.45 * sr), (size_t) (0.55 * sr));
        check (st <= 1.2 * maxStep (s), "Plosive Amount to 0 during reduction: no jump (max step)", st);
    }

    // A bogus sample rate (0) does not hang or produce NaN.
    {
        auto p = vd::Params();
        p.denoiseOn = p.declickOn = p.humOn = p.feedbackOn = true;
        vd::Engine eng;
        eng.setParams (p);
        eng.prepare (0.0, 256, 1);
        std::vector<float> s (4096);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (float) (0.1 * gauss (rng));
        for (int t = 0; t < 4096; t += 256) { float* ptr[1] = { s.data() + t }; eng.process (ptr, 1, 256); }
        check (allFinite (s), "prepare() with sample rate 0 falls back safely");
    }

    // Learned profile: committed when Learn goes off, published copy matches, and reading it
    // from another thread while the audio thread keeps learning is race-free (run under TSan).
    {
        vd::Denoiser dn;
        dn.prepare (sr, 1, vd::LatencyMode::low);
        auto p = allOff();
        p.denoiseOn = true;
        std::vector<float> s (2048);
        auto feed = [&] (bool learn, int blocks) {
            p.learn = learn;
            for (int b = 0; b < blocks; ++b)
            {
                for (auto& v : s) v = (float) (0.05 * gauss (rng));
                float* ptr[1] = { s.data() };
                dn.process (ptr, 1, (int) s.size(), p);
            }
        };
        std::vector<double> snap;
        vd::LatencyMode m {};
        const bool none = ! dn.snapshotLearnedProfile (snap, m);
        feed (true, 10);
        feed (false, 1);
        const bool got = dn.snapshotLearnedProfile (snap, m);
        bool equal = got && snap == dn.learnedProfile() && m == vd::LatencyMode::low;
        check (none && equal && dn.hasLearnedProfile(), "Learned profile is published after Learn goes off");

        std::atomic<bool> stop { false };
        std::atomic<int> reads { 0 }, badReads { 0 };
        std::thread reader ([&] {
            std::vector<double> v;
            vd::LatencyMode mm {};
            while (! stop.load())
            {
                if (dn.snapshotLearnedProfile (v, mm))
                {
                    if ((int) v.size() != dn.numBins()) ++badReads;
                    for (double x : v) if (! std::isfinite (x) || x < 0.0) { ++badReads; break; }
                }
                (void) dn.hasLearnedProfile();
                ++reads;
            }
        });
        for (int cycle = 0; cycle < 40; ++cycle) { feed (true, 2); feed (false, 1); }
        stop = true;
        reader.join();
        check (badReads.load() == 0 && reads.load() > 0, "Concurrent profile snapshots while learning: no torn reads", reads.load());
    }

    std::printf ("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
