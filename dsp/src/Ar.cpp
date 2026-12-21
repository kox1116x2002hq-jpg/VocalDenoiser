// SPDX-License-Identifier: Proprietary
#include "vd/Ar.h"

#include <algorithm>
#include <cmath>

namespace vd {

void ArModel::prepare (int order, int maxUnknown, int maxWindow)
{
    P = order;
    maxU = maxUnknown;
    c.assign ((size_t) P + 1, 0.0);
    c[0] = 1.0;
    r.assign ((size_t) P + 1, 0.0);
    tmp.assign ((size_t) P + 1, 0.0);
    rc.assign ((size_t) P + 1, 0.0);
    chol.assign ((size_t) maxU * (size_t) maxU, 0.0);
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

    if (r[0] < 1e-18)
        return false;

    // Light regularisation (white-noise floor at -60 dB) keeps the model stable on pure tones.
    r[0] *= 1.0 + 1e-6;

    // Levinson-Durbin recursion.
    std::fill (tmp.begin(), tmp.end(), 0.0);
    tmp[0] = 1.0;
    double err = r[0];
    for (int i = 1; i <= P; ++i)
    {
        double acc = r[(size_t) i];
        for (int j = 1; j < i; ++j)
            acc += tmp[(size_t) j] * r[(size_t) (i - j)];
        const double k = -acc / err;

        for (int j = 0; j <= P; ++j)
            rc[(size_t) j] = tmp[(size_t) j];
        for (int j = 1; j < i; ++j)
            tmp[(size_t) j] = rc[(size_t) j] + k * rc[(size_t) (i - j)];
        tmp[(size_t) i] = k;

        err *= (1.0 - k * k);
        if (err <= 1e-30)
            break;
    }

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

    // Normal equations: sum_j R(i-j) x_j = -sum_known R(i-j) x_known.
    for (int i = 0; i < m; ++i)
    {
        double s = 0.0;
        const int gi = a + i;
        for (int j = gi - P; j < a; ++j)
            if (j >= gi - P)
                s += R (gi - j) * x[j];
        for (int j = b; j <= gi + P; ++j)
            s += R (gi - j) * x[j];
        rhs[(size_t) i] = -s;

        for (int j = 0; j <= i; ++j)
            chol[(size_t) i * (size_t) m + (size_t) j] = R (i - j);
        chol[(size_t) i * (size_t) m + (size_t) i] += 1e-9 * rc[0] + 1e-15;
    }

    // Cholesky factorisation (lower triangle, in place).
    for (int j = 0; j < m; ++j)
    {
        double d = chol[(size_t) j * (size_t) m + (size_t) j];
        for (int k = 0; k < j; ++k)
        {
            const double l = chol[(size_t) j * (size_t) m + (size_t) k];
            d -= l * l;
        }
        if (d <= 0.0)
            return false;
        d = std::sqrt (d);
        chol[(size_t) j * (size_t) m + (size_t) j] = d;

        for (int i = j + 1; i < m; ++i)
        {
            double s = chol[(size_t) i * (size_t) m + (size_t) j];
            for (int k = 0; k < j; ++k)
                s -= chol[(size_t) i * (size_t) m + (size_t) k] * chol[(size_t) j * (size_t) m + (size_t) k];
            chol[(size_t) i * (size_t) m + (size_t) j] = s / d;
        }
    }

    // Forward then backward substitution.
    for (int i = 0; i < m; ++i)
    {
        double s = rhs[(size_t) i];
        for (int k = 0; k < i; ++k)
            s -= chol[(size_t) i * (size_t) m + (size_t) k] * rhs[(size_t) k];
        rhs[(size_t) i] = s / chol[(size_t) i * (size_t) m + (size_t) i];
    }
    for (int i = m - 1; i >= 0; --i)
    {
        double s = rhs[(size_t) i];
        for (int k = i + 1; k < m; ++k)
            s -= chol[(size_t) k * (size_t) m + (size_t) i] * rhs[(size_t) k];
        rhs[(size_t) i] = s / chol[(size_t) i * (size_t) m + (size_t) i];
    }

    for (int i = 0; i < m; ++i)
        x[a + i] = (float) rhs[(size_t) i];
    return true;
}

} // namespace vd
