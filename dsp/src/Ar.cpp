// SPDX-License-Identifier: Proprietary
#include "vd/Ar.h"

#include <algorithm>
#include <cmath>
#include "vd/Finite.h"

namespace vd {

namespace { inline bool finite (double v) noexcept { return isFiniteBits (v); } }

void ArModel::prepare (int order, int maxUnknown, int maxWindow)
{
    P = order;
    maxU = maxUnknown;
    c.assign ((size_t) P + 1, 0.0);
    c[0] = 1.0;
    r.assign ((size_t) P + 1, 0.0);
    tmp.assign ((size_t) P + 1, 0.0);
    rc.assign ((size_t) P + 1, 0.0);
    // The LSAR normal matrix is banded (half-bandwidth P), so is its Cholesky factor:
    // row i keeps columns i-P .. i only.
    chol.assign ((size_t) maxU * (size_t) (P + 1), 0.0);
    rhs.assign ((size_t) maxU, 0.0);
    win.assign ((size_t) maxWindow, 0.0);
    buf.assign ((size_t) maxWindow, 0.0);
}

bool ArModel::estimate (const float* x, const unsigned char* mask, int len) noexcept
{
    len = std::min (len, (int) buf.size());
    if (len <= 2 * P)
        return false;

    for (int i = 0; i < len; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2.0 * 3.14159265358979323846 * (i + 0.5) / len);
        buf[(size_t) i] = (mask == nullptr || mask[i]) ? w * x[i] : 0.0;
    }
    for (int k = 0; k <= P; ++k)
    {
        double s = 0.0;
        for (int i = k; i < len; ++i)
            s += buf[(size_t) i] * buf[(size_t) (i - k)];
        r[(size_t) k] = s;
    }

    // Written so that NaN fails the test (NaN compares false).
    if (! (r[0] >= 1e-18) || ! finite (r[0]))
        return false;
    for (int k = 1; k <= P; ++k)
        if (! finite (r[(size_t) k]))
            return false;

    // Light regularisation (white-noise floor at -60 dB) keeps the model stable on pure tones.
    r[0] *= 1.0 + 1e-6;

    // Levinson-Durbin recursion. A reflection coefficient |k| >= 1 (or a non-finite value)
    // means the model would be unstable: stop and keep the previous model.
    std::fill (tmp.begin(), tmp.end(), 0.0);
    tmp[0] = 1.0;
    double err = r[0];
    for (int i = 1; i <= P; ++i)
    {
        if (! (err > 1e-30))
            break;   // the lower-order model already predicts perfectly: keep it
        double acc = r[(size_t) i];
        for (int j = 1; j < i; ++j)
            acc += tmp[(size_t) j] * r[(size_t) (i - j)];
        const double k = -acc / err;
        if (! finite (k) || ! (std::abs (k) < 1.0))
            return false;

        for (int j = 0; j <= P; ++j)
            rc[(size_t) j] = tmp[(size_t) j];
        for (int j = 1; j < i; ++j)
            tmp[(size_t) j] = rc[(size_t) j] + k * rc[(size_t) (i - j)];
        tmp[(size_t) i] = k;

        err *= (1.0 - k * k);
    }

    for (int j = 0; j <= P; ++j)
        if (! finite (tmp[(size_t) j]))
            return false;
    for (int j = 0; j <= P; ++j)
        c[(size_t) j] = tmp[(size_t) j];
    return true;
}

double ArModel::forwardResidual (const float* x, int n) const noexcept
{
    double s = 0.0;
    for (int k = 0; k <= P; ++k)
        s += c[(size_t) k] * x[n - k];
    return s;
}

double ArModel::backwardResidual (const float* x, int n) const noexcept
{
    double s = 0.0;
    for (int k = 0; k <= P; ++k)
        s += c[(size_t) k] * x[n + k];
    return s;
}

bool ArModel::interpolate (float* x, int a, int b) noexcept
{
    const int m = b - a;
    if (m <= 0)
        return true;
    if (m > maxU)
        return false;

    // Autocorrelation of the prediction-error filter.
    for (int d = 0; d <= P; ++d)
    {
        double s = 0.0;
        for (int k = 0; k + d <= P; ++k)
            s += c[(size_t) k] * c[(size_t) (k + d)];
        rc[(size_t) d] = s;
    }

    auto R = [this] (int d) { d = std::abs (d); return d <= P ? rc[(size_t) d] : 0.0; };

    // Normal equations: sum_j R(i-j) x_j = -sum_known R(i-j) x_known. The matrix is a banded
    // Toeplitz matrix (R(d) = 0 for |d| > P), so a banded Cholesky solves it exactly in
    // O(m P^2) instead of O(m^3): m = 512, P = 24 needs ~0.3 M multiply-adds instead of ~45 M.
    const int W = P + 1;
    auto L = [this, W] (int i, int j) -> double& { return chol[(size_t) i * (size_t) W + (size_t) (j - i + P)]; };

    for (int i = 0; i < m; ++i)
    {
        double s = 0.0;
        const int gi = a + i;
        for (int j = std::max (gi - P, a - P); j < a; ++j)
            s += R (gi - j) * x[j];
        for (int j = b; j <= gi + P; ++j)
            s += R (gi - j) * x[j];
        rhs[(size_t) i] = -s;

        for (int j = std::max (0, i - P); j <= i; ++j)
            L (i, j) = R (i - j);
        L (i, i) += 1e-9 * rc[0] + 1e-15;
    }

    // Banded Cholesky factorisation (lower triangle, in place).
    for (int j = 0; j < m; ++j)
    {
        double d = L (j, j);
        for (int k = std::max (0, j - P); k < j; ++k)
            d -= L (j, k) * L (j, k);
        if (! (d > 0.0) || ! finite (d))
            return false;
        d = std::sqrt (d);
        L (j, j) = d;

        const int iEnd = std::min (m - 1, j + P);
        for (int i = j + 1; i <= iEnd; ++i)
        {
            double s = L (i, j);
            for (int k = std::max (0, i - P); k < j; ++k)
                s -= L (i, k) * L (j, k);
            L (i, j) = s / d;
        }
    }

    // Forward then backward substitution.
    for (int i = 0; i < m; ++i)
    {
        double s = rhs[(size_t) i];
        for (int k = std::max (0, i - P); k < i; ++k)
            s -= L (i, k) * rhs[(size_t) k];
        rhs[(size_t) i] = s / L (i, i);
    }
    for (int i = m - 1; i >= 0; --i)
    {
        double s = rhs[(size_t) i];
        const int kEnd = std::min (m - 1, i + P);
        for (int k = i + 1; k <= kEnd; ++k)
            s -= L (k, i) * rhs[(size_t) k];
        rhs[(size_t) i] = s / L (i, i);
    }

    // Leave the samples untouched if anything went wrong numerically.
    for (int i = 0; i < m; ++i)
        if (! finite (rhs[(size_t) i]))
            return false;
    for (int i = 0; i < m; ++i)
        x[a + i] = (float) rhs[(size_t) i];
    return true;
}

} // namespace vd
