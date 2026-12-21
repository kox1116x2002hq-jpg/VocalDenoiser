// SPDX-License-Identifier: Proprietary
// Autoregressive (linear prediction) modelling and least-squares AR interpolation (LSAR).
// Used by the declipper and the declicker to rebuild missing or damaged samples.
#pragma once

#include <vector>

namespace vd {

class ArModel
{
public:
    // order: model order P. maxUnknown: largest gap the interpolator will solve.
    void prepare (int order, int maxUnknown, int maxWindow);

    int order() const noexcept { return P; }

    // Estimates the prediction-error filter c[0..P] (c[0] = 1) from x[0..len) using a Hann
    // window. Samples whose mask value is false are left out of the autocorrelation.
    // Returns false if the segment is silent (the previous model is kept).
    bool estimate (const float* x, const unsigned char* mask, int len) noexcept;

    const double* coeffs() const noexcept { return c.data(); }

    // Forward prediction residual e[n] = sum_k c[k] x[n-k]. Needs x[n-P .. n].
    double forwardResidual (const float* x, int n) const noexcept;
    // Backward prediction residual b[n] = sum_k c[k] x[n+k]. Needs x[n .. n+P].
    double backwardResidual (const float* x, int n) const noexcept;

    // Replaces x[a .. b) by its least-squares AR interpolation. Needs P valid samples on
    // both sides: x[a-P .. a) and x[b .. b+P). Returns false if the gap is too long.
    bool interpolate (float* x, int a, int b) noexcept;

private:
    int P = 0, maxU = 0;
    std::vector<double> c, r, tmp, rc, chol, rhs, win, buf;
};

} // namespace vd
