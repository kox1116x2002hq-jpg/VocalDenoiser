// SPDX-License-Identifier: Proprietary
// Biquad filters (RBJ Audio EQ Cookbook), transposed direct form II, double state.
#pragma once

#include <cmath>

namespace vd {

constexpr double kPi = 3.14159265358979323846;

struct BiquadCoeffs
{
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

    static BiquadCoeffs identity() { return {}; }

    static BiquadCoeffs lowpass (double sr, double f, double q)
    {
        const double w = 2.0 * kPi * f / sr, cw = std::cos (w), al = std::sin (w) / (2.0 * q);
        const double a0 = 1.0 + al;
        return { (1.0 - cw) * 0.5 / a0, (1.0 - cw) / a0, (1.0 - cw) * 0.5 / a0, -2.0 * cw / a0, (1.0 - al) / a0 };
    }

    static BiquadCoeffs highpass (double sr, double f, double q)
    {
        const double w = 2.0 * kPi * f / sr, cw = std::cos (w), al = std::sin (w) / (2.0 * q);
        const double a0 = 1.0 + al;
        return { (1.0 + cw) * 0.5 / a0, -(1.0 + cw) / a0, (1.0 + cw) * 0.5 / a0, -2.0 * cw / a0, (1.0 - al) / a0 };
    }

    // First-order high-pass expressed as a biquad (used for odd Butterworth orders).
    static BiquadCoeffs highpass1 (double sr, double f)
    {
        const double k = std::tan (kPi * f / sr);
        const double a0 = 1.0 + k;
        return { 1.0 / a0, -1.0 / a0, 0.0, (k - 1.0) / a0, 0.0 };
    }

    // Peaking EQ. gainDb < 0 gives a cut ("soft notch") whose depth is exactly gainDb at f.
    static BiquadCoeffs peaking (double sr, double f, double q, double gainDb)
    {
        const double A = std::pow (10.0, gainDb / 40.0);
        const double w = 2.0 * kPi * f / sr, cw = std::cos (w), al = std::sin (w) / (2.0 * q);
        const double a0 = 1.0 + al / A;
        return { (1.0 + al * A) / a0, -2.0 * cw / a0, (1.0 - al * A) / a0, -2.0 * cw / a0, (1.0 - al / A) / a0 };
    }

    // Magnitude response at frequency f (for tests and analysis).
    double magnitudeAt (double sr, double f) const
    {
        const double w = 2.0 * kPi * f / sr;
        const double c1 = std::cos (w), s1 = std::sin (w), c2 = std::cos (2 * w), s2 = std::sin (2 * w);
        const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
        const double dr = 1.0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
        return std::sqrt ((nr * nr + ni * ni) / (dr * dr + di * di));
    }
};

class Biquad
{
public:
    void setCoeffs (const BiquadCoeffs& c) noexcept { k = c; }
    const BiquadCoeffs& coeffs() const noexcept { return k; }
    void reset() noexcept { z1 = z2 = 0.0; }

    inline double process (double x) noexcept
    {
        const double y = k.b0 * x + z1;
        z1 = k.b1 * x - k.a1 * y + z2;
        z2 = k.b2 * x - k.a2 * y;
        return y;
    }

    // Flush tiny state values so that silence never produces denormals.
    void sanitize() noexcept
    {
        if (std::abs (z1) < 1e-30) z1 = 0.0;
        if (std::abs (z2) < 1e-30) z2 = 0.0;
    }

private:
    BiquadCoeffs k;
    double z1 = 0.0, z2 = 0.0;
};

} // namespace vd
