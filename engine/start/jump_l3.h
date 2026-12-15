// SPDX-License-Identifier: GPL-3.0-or-later
// Jump on L3 (Classic), a game setting (jump_l3=1 in bbport.ini, or BB_JUMP_L3=1, which wins): the dash jump moves from the roll button to L3, pressed while
// dashing, so a roll out of a sprint rolls; nothing else changes (no standing jump, no jump attack, ladders as
// before). bb-start makes the changed player script from the player's own c0000.hks at every
// start (mods.cpp JumpL3Layer): no game file ships with Nightwatch. Header only for tests/test_jump_l3.cpp.
//
// What the game does (1.09, action/script/c0000.hks, Havok Script bytecode, big endian): one function of the player
// script tests, in this order, `env(ActionRequest, Arm_Rolling) == TRUE and env(GetSpEffectId, 390) == TRUE` (the
// roll button pressed again in the 0.2 s after a dash: hkbFireEvent "W_Jump", the only place that fires it) and then
// `env(ActionRequest, Arm_Rolling) == TRUE and ...` (the roll). A global read is two words: op 91 with the name's
// constant index in bits 8..24, then op 76 naming the name's cache slot (the nil constant after the name) in bits
// 8..16. The change appends 13.0 (Arm_L3) and 391.0 (SpEffect 391, on while dashing: a000_005000's TAE) and two nil
// fillers to the function's constants (12 bytes, so every later code array keeps its 4-byte alignment), turns the
// test's two-word read of Arm_Rolling into LOADK 13.0 twice (a read of a new "Arm_L3" global constant read nil: LIVE
// headless 16 Dec 2026) and its SpEffect number into 391: L3 while dashing jumps. The roll's read keeps Arm_Rolling.
// The game answers Arm_L3 itself, as a press: env ActionRequest (id 0 of the env function 0x1a13760, case 0x1a137b5)
// tests bit `arm` of the chr's request module [[chr + 0x3B0] + 0x80], its mask +0x20 (or +0x30, by a flag of the
// chr's owner), and the player's pad code (0x1526750, keys by arm in the table at 0x4731250, L3 = key 85) sets bit 13
// of +0x20 in the frame L3 goes down, dash or not (LIVE headless 16 Dec 2026): a held L3 does not jump again, and no
// engine hook is needed.
// A plain-text player script (a mod's decomp, e.g. Nocturne's) gets Arm_L3 and 391 in that one test.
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
constexpr const char* kPatchedSha256 = "be6ecfbd51c71d3db040f554d0847688a89ebcd3325383807b6e591deb8f43fd";
constexpr std::size_t kVanillaSize = 760643;
constexpr std::size_t kJumpRead = 0x1e450;      // op 91, K77 "Arm_Rolling" (pc 706 of the function at 0x1d932)
constexpr std::size_t kJumpSlot = 0x1e454;      // op 76, slot K78
constexpr std::size_t kDashLoad = 0x1e478;      // LOADK K80 390.0 (pc 716), the SpEffect the test asks
constexpr std::size_t kConstCount = 0x1f188;    // 152 constants
constexpr std::size_t kConstEnd = 0x1fc8f;      // after the last constant ("W_Gesture"), before the debug flag
constexpr std::uint32_t kReadOld = 0xb6004d02, kReadNew = 0x32009802;  // global read K77 -> LOADK R2, K152 13.0
constexpr std::uint32_t kSlotOld = 0x98004e14, kSlotNew = 0x32009802;  // its slot word -> the same LOADK again
constexpr std::uint32_t kLoadOld = 0x32005002, kLoadNew = 0x32009902;  // K80 390.0 -> K153 391.0
constexpr std::uint32_t kCountOld = 152, kCountNew = 156;
// 13.0 and 391.0 (type 3, a big-endian float each), 2 nil fillers: 12 bytes.
constexpr unsigned char kAdded[12] = {3, 0x41, 0x50, 0x00, 0x00, 3, 0x43, 0xc3, 0x80, 0x00, 0, 0};
constexpr std::string_view kTextOld = "env(ActionRequest, Arm_Rolling) == TRUE and env(GetSpEffectId, 390) == TRUE";
constexpr std::string_view kTextNew = "env(ActionRequest, Arm_L3) == TRUE and env(GetSpEffectId, 391) == TRUE";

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
            Be32(in, kDashLoad) != kLoadOld || Be32(in, kConstCount) != kCountOld || Be32(in, kConstEnd) != 1) {
            if (why) *why = "the player script is not the game's 1.09 file";
            return std::nullopt;
        }
        std::string out(in.substr(0, kConstEnd));
        out.append(reinterpret_cast<const char*>(kAdded), sizeof(kAdded));
        out.append(in.substr(kConstEnd));
        PutBe32(out, kJumpRead, kReadNew);
        PutBe32(out, kJumpSlot, kSlotNew);
        PutBe32(out, kDashLoad, kLoadNew);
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
