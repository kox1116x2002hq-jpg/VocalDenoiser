// SPDX-License-Identifier: Proprietary
// Small self-contained radix-2 complex FFT. All memory is allocated in prepare().
#pragma once

#include <complex>
#include <vector>

namespace vd {

class Fft
{
public:
    using cpx = std::complex<double>;

    // size must be a power of two.
    void prepare (int size);
    int size() const noexcept { return n; }

    // In-place forward transform (no scaling).
    void forward (cpx* data) const noexcept { transform (data, false); }
    // In-place inverse transform, scaled by 1/N.
    void inverse (cpx* data) const noexcept;

private:
    void transform (cpx* data, bool inv) const noexcept;

    int n = 0;
    std::vector<int> bitrev;
    std::vector<cpx> twiddle;
};

} // namespace vd
