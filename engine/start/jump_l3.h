// SPDX-License-Identifier: GPL-3.0-or-later
// Jump on L3 (Classic), a game setting (BB_JUMP_L3=1): the dash jump moves from the roll button to L3. It still needs
// the dash, as the game's own jump does, so a roll out of a sprint rolls; nothing else changes (no standing jump, no
// jump attack, ladders as before). bb-start makes the changed player script from the player's own c0000.hks at every
// start (mods.cpp JumpL3Layer): no game file ships with Nightwatch. Header only for tests/test_jump_l3.cpp.
//
// What the game does (1.09, action/script/c0000.hks, Havok Script bytecode, big endian): one function of the player
// script tests, in this order, `env(ActionRequest, Arm_Rolling) == TRUE and env(GetSpEffectId, 390) == TRUE` (the
// roll button while dashing: hkbFireEvent "W_Jump", the only place that fires it) and then
// `env(ActionRequest, Arm_Rolling) == TRUE and ...` (the roll). A global read is two words: op 91 with the name's
// constant index in bits 8..24, then op 76 naming the name's cache slot (the nil constant after the name) in bits 8..16.
// Arm_L3 (13) is a global of the script's main chunk but not a constant of that function, so the change appends
// "Arm_L3" and its nil slot to the function's constants (plus three nil fillers: 20 bytes, so every later code array
// keeps its 4-byte alignment) and points the first read at them. The roll's read keeps Arm_Rolling.
// A plain-text player script (a mod's decomp, e.g. Nocturne's) gets Arm_L3 for Arm_Rolling in that one test.
// Anything else is refused and the game keeps its own jump.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace jumpl3 {

constexpr const char* kScript = "dvdroot_ps4/action/script/c0000.hks";
// The 1.09 file and the result (the caller checks both hashes; Patch checks the bytes it changes).
constexpr const char* kVanillaSha256 = "335a1af801d4f2108fc77d347593a2ca65a43f5dd6e23348f47d953606d34c59";
constexpr const char* kPatchedSha256 = "95391b4706a3d8b7a7f2076b995460b66dcfad7df1b0f2771fa951c960247a35";
constexpr std::size_t kVanillaSize = 760643;
constexpr std::size_t kJumpRead = 0x1e450;      // op 91, K77 "Arm_Rolling" (pc 706 of the function at 0x1d932)
constexpr std::size_t kJumpSlot = 0x1e454;      // op 76, slot K78
constexpr std::size_t kConstCount = 0x1f188;    // 152 constants
constexpr std::size_t kConstEnd = 0x1fc8f;      // after the last constant ("W_Gesture"), before the debug flag
constexpr std::uint32_t kReadOld = 0xb6004d02, kReadNew = 0xb6009802;  // K77 -> K152 "Arm_L3"
constexpr std::uint32_t kSlotOld = 0x98004e14, kSlotNew = 0x98009914;  // K78 -> K153 (its nil slot)
constexpr std::uint32_t kCountOld = 152, kCountNew = 157;
// "Arm_L3": type 4 (string), size_t length 7 with its NUL, the text; then 4 nil constants (its slot, 3 fillers).
constexpr unsigned char kAdded[20] = {4, 0, 0, 0, 0, 0, 0, 0, 7, 'A', 'r', 'm', '_', 'L', '3', 0, 0, 0, 0, 0};
constexpr std::string_view kTextOld = "env(ActionRequest, Arm_Rolling) == TRUE and env(GetSpEffectId, 390) == TRUE";
constexpr std::string_view kTextNew = "env(ActionRequest, Arm_L3) == TRUE and env(GetSpEffectId, 390) == TRUE";

inline std::uint32_t Be32(std::string_view b, std::size_t at) {
    return std::uint32_t(std::uint8_t(b[at])) << 24 | std::uint32_t(std::uint8_t(b[at + 1])) << 16 |
           std::uint32_t(std::uint8_t(b[at + 2])) << 8 | std::uint32_t(std::uint8_t(b[at + 3]));
}

inline void PutBe32(std::string& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + std::size_t(i)] = char(v >> (24 - 8 * i));
}

inline bool IsBytecode(std::string_view in) { return in.substr(0, 5) == std::string_view("\x1bLuaQ", 5); }

// The changed script, or nothing with the reason in *why. Bytecode: the 1.09 layout only (the caller also checks its
// SHA-256); text: exactly one dash-jump test.
inline std::optional<std::string> Patch(std::string_view in, std::string* why) {
    if (IsBytecode(in)) {
        if (in.size() != kVanillaSize || Be32(in, kJumpRead) != kReadOld || Be32(in, kJumpSlot) != kSlotOld ||
            Be32(in, kConstCount) != kCountOld || Be32(in, kConstEnd) != 1) {
            if (why) *why = "the player script is not the game's 1.09 file";
            return std::nullopt;
        }
        std::string out(in.substr(0, kConstEnd));
        out.append(reinterpret_cast<const char*>(kAdded), sizeof(kAdded));
        out.append(in.substr(kConstEnd));
        PutBe32(out, kJumpRead, kReadNew);
        PutBe32(out, kJumpSlot, kSlotNew);
        PutBe32(out, kConstCount, kCountNew);
        return out;
    }
    const std::size_t at = in.find(kTextOld);
    if (at == std::string_view::npos || in.find(kTextOld, at + 1) != std::string_view::npos) {
        if (why) *why = at == std::string_view::npos ? "the player script (text) has no dash-jump test"
                                                      : "the player script (text) has more than one dash-jump test";
        return std::nullopt;
    }
    std::string out(in.substr(0, at));
    out += kTextNew;
    out += in.substr(at + kTextOld.size());
    return out;
}

} // namespace jumpl3
