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
// A mod's own compiled script (not the 1.09 bytes) gets the same change where the test is found by its shape
// (PatchByShape, tested on re-laid 1.09 variants with shifted offsets and indices, LIVE headless 17 Dec 2026). A
// plain-text player script (a mod's decomp, e.g. Nocturne's) gets Arm_L3 and 391 in that one test.
// Anything else is refused and the game keeps its own jump.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <cstring>
#include <string_view>
#include <vector>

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
// The same line with the game's own env keys (ActionRequest, GetSpEffectId), as other decompilers write it (two mods on
// this machine, 17 Dec 2026); the number 13, as such a script need not define Arm_L3.
constexpr std::string_view kTextOldKeys =
    "env(\"\xe3\x82\xa2\xe3\x82\xaf\xe3\x82\xb7\xe3\x83\xa7\xe3\x83\xb3\xe3\x83\xaa\xe3\x82\xaf\xe3\x82\xa8\xe3\x82\xb9\xe3\x83\x88\", Arm_Rolling) == TRUE and "
    "env(\"\xe7\x89\xb9\xe6\xae\x8a\xe5\x8a\xb9\xe6\x9e\x9c" "ID\xe3\x82\x92\xe5\x8f\x96\xe5\xbe\x97\", 390) == TRUE";
constexpr std::string_view kTextNewKeys =
    "env(\"\xe3\x82\xa2\xe3\x82\xaf\xe3\x82\xb7\xe3\x83\xa7\xe3\x83\xb3\xe3\x83\xaa\xe3\x82\xaf\xe3\x82\xa8\xe3\x82\xb9\xe3\x83\x88\", 13) == TRUE and "
    "env(\"\xe7\x89\xb9\xe6\xae\x8a\xe5\x8a\xb9\xe6\x9e\x9c" "ID\xe3\x82\x92\xe5\x8f\x96\xe5\xbe\x97\", 391) == TRUE";

inline std::uint32_t Be32(std::string_view b, std::size_t at) {
    return std::uint32_t(std::uint8_t(b[at])) << 24 | std::uint32_t(std::uint8_t(b[at + 1])) << 16 |
           std::uint32_t(std::uint8_t(b[at + 2])) << 8 | std::uint32_t(std::uint8_t(b[at + 3]));
}

inline void PutBe32(std::string& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b[at + std::size_t(i)] = char(v >> (24 - 8 * i));
}

inline bool IsBytecode(std::string_view in) { return in.substr(0, 5) == std::string_view("\x1bLuaQ", 5); }

// ---- Any other compiled player script: the test found by its shape (bb-modding tools\jumpl3.py does the same) ----
// The walk reads the whole file with a bound on every read; an unknown constant type, a count past the file or a file
// that does not end where the walk does (12 bytes before the end, as every compiled hks seen: BB 1.09, BB alpha, DS3)
// is refused. Code arrays start at a 4-byte FILE offset (the loader aligns them), so an insert of 4n bytes anywhere
// keeps every later byte as it is.
struct Function {
    std::size_t code = 0, nc = 0, nk_at = 0, k_end = 0;
    std::vector<std::size_t> ks;  // each constant's offset (its type byte)
};

class Walk {
public:
    explicit Walk(std::string_view d) : d_(d) {
        ok_ = d.size() >= 0x12 && IsBytecode(d);
        pos_ = 0x0e;
        std::uint32_t types = 0;
        if (ok_) ok_ = U32(&types) && types < 256;
        for (std::uint32_t i = 0; ok_ && i < types; ++i) {
            std::uint32_t id = 0, n = 0;
            ok_ = U32(&id) && U32(&n) && Skip(n);
        }
        if (ok_) ok_ = Func(0) && pos_ + 12 == d_.size();
    }
    bool ok() const { return ok_; }
    const std::vector<Function>& functions() const { return f_; }
    std::uint32_t Word(const Function& f, std::size_t pc) const { return Be32(d_, f.code + 4 * pc); }
    // The constant at index k is the string `text` / the number `value` (a big-endian float).
    bool IsString(const Function& f, std::size_t k, std::string_view text) const {
        const std::size_t at = f.ks[k];
        if (std::uint8_t(d_[at]) != 4) return false;
        std::uint64_t n = 0;
        for (int i = 0; i < 8; ++i) n = n << 8 | std::uint8_t(d_[at + 1 + std::size_t(i)]);
        return n == text.size() + 1 && d_.substr(at + 9, text.size()) == text && d_[at + 9 + text.size()] == '\0';
    }
    bool IsNumber(const Function& f, std::size_t k, float value) const {
        const std::size_t at = f.ks[k];
        if (std::uint8_t(d_[at]) != 3) return false;
        const std::uint32_t bits = Be32(d_, at + 1);
        float v = 0;
        std::memcpy(&v, &bits, sizeof v);
        return v == value;
    }

private:
    bool Skip(std::uint64_t n) {
        if (n > d_.size() - pos_) return false;
        pos_ += std::size_t(n);
        return true;
    }
    bool U32(std::uint32_t* v) {
        if (d_.size() - pos_ < 4) return false;
        *v = Be32(d_, pos_);
        pos_ += 4;
        return true;
    }
    bool U64(std::uint64_t* v) {
        std::uint32_t hi = 0, lo = 0;
        if (!U32(&hi) || !U32(&lo)) return false;
        *v = std::uint64_t(hi) << 32 | lo;
        return true;
    }
    bool Func(int depth) {
        if (depth > 64 || f_.size() > 100000) return false;
        Function f;
        std::uint32_t nc = 0, nk = 0, debug = 0, children = 0;
        if (!Skip(17) || !U32(&nc)) return false;                 // upvalues, params, vararg, max stack, 0; code count
        if (!Skip((4 - pos_ % 4) % 4) || nc > (d_.size() - pos_) / 4) return false;
        f.code = pos_;
        f.nc = nc;
        pos_ += 4 * std::size_t(nc);
        f.nk_at = pos_;
        if (!U32(&nk) || nk > d_.size() - pos_) return false;
        for (std::uint32_t i = 0; i < nk; ++i) {
            if (pos_ >= d_.size()) return false;
            f.ks.push_back(pos_);
            const std::uint8_t type = std::uint8_t(d_[pos_++]);
            std::uint64_t n = 0;
            if (type == 0) continue;
            if (type == 1 ? !Skip(1) : type == 3 ? !Skip(4) : type != 4 || !U64(&n) || n == 0 || !Skip(n)) return false;
        }
        f.k_end = pos_;
        f_.push_back(f);
        if (!U32(&debug)) return false;
        if (debug) {
            std::uint32_t lines = 0, locals = 0, upvals = 0, skip = 0;
            std::uint64_t n = 0;
            if (!U32(&lines) || !U32(&locals) || !U32(&upvals) || !U32(&skip) || !U32(&skip)) return false;
            if (!U64(&n) || !Skip(n) || !U64(&n) || !Skip(n) || !Skip(4 * std::uint64_t(lines))) return false;
            for (std::uint32_t i = 0; i < locals; ++i)
                if (!U64(&n) || !Skip(n) || !Skip(8)) return false;
            for (std::uint32_t i = 0; i < upvals; ++i)
                if (!U64(&n) || !Skip(n)) return false;
        }
        if (!U32(&children) || children > d_.size() - pos_) return false;
        for (std::uint32_t i = 0; i < children; ++i)
            if (!Func(depth + 1)) return false;
        return true;
    }

    std::string_view d_;
    std::size_t pos_ = 0;
    bool ok_ = false;
    std::vector<Function> f_;
};

constexpr std::uint32_t kOpLoadK = 25, kOpGlobal = 91, kOpGlobalSlot = 76, kBx = 0x1ffff;
// The env keys as the script holds them (UTF-8): ActionRequest, GetSpEffectId.
constexpr std::string_view kKeyAction = "\xe3\x82\xa2\xe3\x82\xaf\xe3\x82\xb7\xe3\x83\xa7\xe3\x83\xb3\xe3\x83\xaa"
                                        "\xe3\x82\xaf\xe3\x82\xa8\xe3\x82\xb9\xe3\x83\x88";
constexpr std::string_view kKeySpEffect = "\xe7\x89\xb9\xe6\xae\x8a\xe5\x8a\xb9\xe6\x9e\x9c\x49\x44\xe3\x82\x92\xe5\x8f"
                                          "\x96\xe5\xbe\x97";

struct Test {
    std::size_t function = 0, read = 0, load = 0;  // the function, the pc of the Arm_Rolling read, of the 390 load
};

// Every dash-jump test, by its shape: in a function whose constants hold the ActionRequest key, "Arm_Rolling", the
// GetSpEffectId key, 390.0 and "W_Jump" (first of each):
//   pc-1 LOADK K(ActionRequest key); pc op 91 K(Arm_Rolling); pc+1 op 76 slot K+1;
//   j (pc+2 .. pc+16) LOADK K(GetSpEffectId key); j+1 LOADK K(390.0);
//   k (j+2 .. j+24) LOADK K("W_Jump"), with no other read of Arm_Rolling from pc+1 to k.
inline std::vector<Test> FindTests(const Walk& w) {
    std::vector<Test> out;
    const auto op = [](std::uint32_t x) { return x >> 25; };
    const auto bx = [](std::uint32_t x) { return (x >> 8) & kBx; };
    for (std::size_t fi = 0; fi < w.functions().size(); ++fi) {
        const Function& f = w.functions()[fi];
        std::size_t kact = 0, kroll = 0, ksp = 0, kjump = 0;
        bool have[4] = {};
        std::vector<bool> k390(f.ks.size());
        for (std::size_t k = 0; k < f.ks.size(); ++k) {
            if (!have[0] && w.IsString(f, k, kKeyAction)) kact = k, have[0] = true;
            if (!have[1] && w.IsString(f, k, "Arm_Rolling")) kroll = k, have[1] = true;
            if (!have[2] && w.IsString(f, k, kKeySpEffect)) ksp = k, have[2] = true;
            if (!have[3] && w.IsString(f, k, "W_Jump")) kjump = k, have[3] = true;
            k390[k] = w.IsNumber(f, k, 390.0f);
        }
        if (!(have[0] && have[1] && have[2] && have[3])) continue;
        const auto loads = [&](std::size_t pc, std::size_t k) {
            return op(w.Word(f, pc)) == kOpLoadK && bx(w.Word(f, pc)) == k;
        };
        const auto rolls = [&](std::size_t pc) {
            return op(w.Word(f, pc)) == kOpGlobal && bx(w.Word(f, pc)) == kroll;
        };
        for (std::size_t pc = 1; pc + 1 < f.nc; ++pc) {
            const std::uint32_t slot = w.Word(f, pc + 1);
            if (!rolls(pc) || !loads(pc - 1, kact) || op(slot) != kOpGlobalSlot || ((slot >> 8) & 0x1ff) != kroll + 1)
                continue;
            for (std::size_t j = pc + 2; j < pc + 17 && j + 1 < f.nc; ++j) {
                const std::size_t k = bx(w.Word(f, j + 1));
                if (!loads(j, ksp) || op(w.Word(f, j + 1)) != kOpLoadK || k >= k390.size() || !k390[k]) continue;
                for (std::size_t q = j + 2; q < j + 25 && q < f.nc; ++q) {
                    if (!loads(q, kjump)) continue;
                    bool again = false;
                    for (std::size_t i = pc + 1; i < q; ++i) again = again || rolls(i);
                    if (!again) out.push_back({fi, pc, j + 1});
                    break;
                }
                break;
            }
        }
    }
    return out;
}

// The pattern route's change, the same as the 1.09 one: 13.0 and 391.0 appended to the test's function (+ nil
// fillers to 4n bytes), the two-word read becomes LOADK 13.0 twice, the 390 load 391. Checked after: the result walks
// to its end with the same functions, and has no dash-jump test left.
inline std::optional<std::string> PatchByShape(std::string_view in, std::string* why) {
    const Walk w(in);
    if (!w.ok()) {
        if (why) *why = "the player script (compiled) is not laid out as a Havok script this start can read";
        return std::nullopt;
    }
    const std::vector<Test> tests = FindTests(w);
    if (tests.size() != 1) {
        if (why) *why = tests.empty() ? "the player script (compiled) has no dash-jump test"
                                      : "the player script (compiled) has more than one dash-jump test";
        return std::nullopt;
    }
    const Function& f = w.functions()[tests[0].function];
    const std::size_t knew = f.ks.size();
    if (knew + 4 > kBx) {
        if (why) *why = "the player script's jump function has too many constants";
        return std::nullopt;
    }
    const std::uint32_t read = w.Word(f, tests[0].read), load = w.Word(f, tests[0].load);
    const std::uint32_t loadk13 = kOpLoadK << 25 | std::uint32_t(knew) << 8 | (read & 0xff);
    const std::uint32_t loadk391 = (load & ~(kBx << 8)) | std::uint32_t(knew + 1) << 8;
    std::string out(in.substr(0, f.k_end));
    out.append(reinterpret_cast<const char*>(kAdded), sizeof(kAdded));  // 13.0, 391.0, 2 nils: 12 bytes
    out.append(in.substr(f.k_end));
    PutBe32(out, f.code + 4 * tests[0].read, loadk13);
    PutBe32(out, f.code + 4 * (tests[0].read + 1), loadk13);
    PutBe32(out, f.code + 4 * tests[0].load, loadk391);
    PutBe32(out, f.nk_at, std::uint32_t(knew + 4));
    const Walk after(out);
    if (!after.ok() || after.functions().size() != w.functions().size() || !FindTests(after).empty() ||
        after.functions()[tests[0].function].ks.size() != knew + 4) {
        if (why) *why = "the changed player script did not check out";
        return std::nullopt;
    }
    return out;
}

inline bool IsVanillaLayout(std::string_view in) {
    return in.size() == kVanillaSize && Be32(in, kJumpRead) == kReadOld && Be32(in, kJumpSlot) == kSlotOld &&
           Be32(in, kDashLoad) == kLoadOld && Be32(in, kConstCount) == kCountOld && Be32(in, kConstEnd) == 1;
}

// The changed script, or nothing with the reason in *why. Bytecode: the 1.09 file at its fixed offsets (the caller also
// checks both SHA-256s), any other compiled script by the test's shape (PatchByShape); text: exactly one dash-jump
// line (English env names, or the game's own keys as some decompilers write them).
inline std::optional<std::string> Patch(std::string_view in, std::string* why) {
    if (IsBytecode(in)) {
        if (!IsVanillaLayout(in)) return PatchByShape(in, why);
        std::string out(in.substr(0, kConstEnd));
        out.append(reinterpret_cast<const char*>(kAdded), sizeof(kAdded));
        out.append(in.substr(kConstEnd));
        PutBe32(out, kJumpRead, kReadNew);
        PutBe32(out, kJumpSlot, kSlotNew);
        PutBe32(out, kDashLoad, kLoadNew);
        PutBe32(out, kConstCount, kCountNew);
        return out;
    }
    std::size_t hits = 0, at = 0;
    std::string_view from, to;
    for (const auto& [o, n] : {std::pair{kTextOld, kTextNew}, std::pair{kTextOldKeys, kTextNewKeys}}) {
        for (std::size_t p = in.find(o); p != std::string_view::npos; p = in.find(o, p + 1)) ++hits, at = p, from = o, to = n;
    }
    if (hits != 1) {
        if (why) *why = hits == 0 ? "the player script (text) has no dash-jump test"
                                  : "the player script (text) has more than one dash-jump test";
        return std::nullopt;
    }
    std::string out(in.substr(0, at));
    out += to;
    out += in.substr(at + from.size());
    return out;
}

} // namespace jumpl3
