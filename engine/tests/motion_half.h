// SPDX-License-Identifier: GPL-2.0-or-later
// Half floats as packHalf2x16 makes them, for the tests of the object motion target.
#pragma once

#include <cmath>
#include <cstdint>

namespace MotionHalf {

/// Rounded to the nearest half float (ties to even), or towards zero: SPIR-V allows either.
inline std::uint16_t Pack(float value, bool nearest = true) {
    const std::uint16_t sign = std::signbit(value) ? 0x8000 : 0;
    const double a = std::fabs(double(value));
    if (a == 0.0) {
        return sign;
    }
    int e = 0;
    std::frexp(a, &e); // a = m * 2^e, m in [0.5, 1)
    const int exponent = e - 1 < -14 ? -14 : e - 1;
    const double steps = std::ldexp(a, 10 - exponent); // [1024, 2048), below 1024 for denormals
    const auto n = std::uint32_t(nearest ? std::nearbyint(steps) : std::floor(steps));
    const std::uint32_t bits = n < 1024 ? n : (std::uint32_t(exponent + 14) << 10) + n;
    return std::uint16_t(sign | (bits > 0x7c00 ? 0x7c00 : bits));
}

inline float Unpack(std::uint16_t v) {
    const int e = (v >> 10) & 31;
    const float m = float(v & 1023);
    const float a = e == 0 ? std::ldexp(m, -24) : std::ldexp(1.0f + m / 1024.0f, e - 15);
    return v & 0x8000 ? -a : a;
}

} // namespace MotionHalf
