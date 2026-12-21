// SPDX-License-Identifier: Proprietary
#include "vd/Fft.h"

#include <cmath>
#include <stdexcept>

namespace vd {

void Fft::prepare (int size)
{
    if (size < 2 || (size & (size - 1)) != 0)
        throw std::invalid_argument ("FFT size must be a power of two");

    n = size;
    int bits = 0;
    while ((1 << bits) < n)
        ++bits;

    bitrev.assign ((size_t) n, 0);
    for (int i = 0; i < n; ++i)
    {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b))
                r |= 1 << (bits - 1 - b);
        bitrev[(size_t) i] = r;
    }

    twiddle.resize ((size_t) n / 2);
    for (int i = 0; i < n / 2; ++i)
        twiddle[(size_t) i] = std::polar (1.0, -2.0 * 3.14159265358979323846 * i / n);
}

void Fft::transform (cpx* d, bool inv) const noexcept
{
    for (int i = 0; i < n; ++i)
    {
        const int j = bitrev[(size_t) i];
        if (j > i)
            std::swap (d[i], d[j]);
    }

    for (int len = 2; len <= n; len <<= 1)
    {
        const int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len)
        {
            for (int k = 0; k < half; ++k)
            {
                cpx w = twiddle[(size_t) (k * step)];
                if (inv)
                    w = std::conj (w);
                const cpx t = w * d[i + k + half];
                d[i + k + half] = d[i + k] - t;
                d[i + k] += t;
            }
        }
    }
}

void Fft::inverse (cpx* data) const noexcept
{
    transform (data, true);
    const double s = 1.0 / n;
    for (int i = 0; i < n; ++i)
        data[i] *= s;
}

} // namespace vd
