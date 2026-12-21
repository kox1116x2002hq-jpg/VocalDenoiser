// SPDX-License-Identifier: Proprietary
// Bit-level finiteness tests. Unlike std::isfinite they keep working under -ffast-math and
// MSVC /fp:fast (used for vd_dsp), where the compiler may assume NaN / Inf never occur.
#pragma once

#include <cstdint>
#include <cstring>

namespace vd {

inline bool isFiniteBits (float v) noexcept
{
    std::uint32_t u;
    std::memcpy (&u, &v, sizeof u);
    return (u & 0x7f800000u) != 0x7f800000u;
}

inline bool isFiniteBits (double v) noexcept
{
    std::uint64_t u;
    std::memcpy (&u, &v, sizeof u);
    return (u & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}

} // namespace vd
