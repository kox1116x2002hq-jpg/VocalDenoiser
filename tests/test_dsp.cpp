// SPDX-License-Identifier: Proprietary
// Unit tests for the DSP library. Self-contained (no test framework needed): returns non-zero
// on failure and prints one line per check.
#include "vd/Ar.h"
#include "vd/Engine.h"
#include "vd/Fft.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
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

    std::printf ("%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
