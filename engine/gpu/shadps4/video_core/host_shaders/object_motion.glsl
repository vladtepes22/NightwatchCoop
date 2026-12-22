// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: a pixel of the object motion target (runtime_info.h, MotionVectors), read as integers in
// both of its formats: rg = vector in pixels (previous - current), b = valid, a = written depth.
//   RG32UI (packed): r = packHalf2x16(vector), g = the depth's bits, -1 never written, -2 written
//     without a vector. An integer image without b and a gives 0 and 1 there.
//   RGBA32F through an RGBA32UI view (BB_OBJECT_MOTION_PACKED=0): the four values. b = 0 with a = 1
//     as an integer would be a depth of 1.4e-45 without a vector: it does not occur.
vec4 ObjectMotion(uvec4 raw) {
    if (raw.b != 0u || raw.a != 1u) {
        return uintBitsToFloat(raw);
    }
    const float depth = uintBitsToFloat(raw.g);
    if (depth == -1.0) {
        return vec4(0.0);
    }
    return vec4(unpackHalf2x16(raw.r), depth >= 0.0 ? 1.0 : 0.0, depth);
}
