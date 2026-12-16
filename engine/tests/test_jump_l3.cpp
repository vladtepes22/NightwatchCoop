// SPDX-License-Identifier: GPL-3.0-or-later
// Jump on L3 (start/jump_l3.h): the dash-jump test of the player script moves from the roll button to L3 while dashing,
// in the 1.09 bytecode, in any compiled script by the test's shape (made-up scripts built here) and in a plain-text
// script; anything else is refused. No game file: a stand-in buffer holds the
// bytes the patch reads at their 1.09 offsets.
#include "start/jump_l3.h"

#include <cassert>
#include <cstring>
#include <vector>
#include <cstdio>
#include <string>

using namespace jumpl3;

namespace {

std::string StandIn() {
    std::string b(kVanillaSize, '\x5a');
    b.replace(0, 5, "\x1bLuaQ", 5);
    PutBe32(b, kJumpRead, kReadOld);
    PutBe32(b, kJumpSlot, kSlotOld);
    PutBe32(b, kDashLoad, kLoadOld);
    PutBe32(b, kConstCount, kCountOld);
    PutBe32(b, kConstEnd, 1);
    return b;
}

void Bytecode() {
    const std::string in = StandIn();
    std::string why;
    const auto out = Patch(in, &why);
    assert(out && why.empty());
    assert(out->size() == in.size() + sizeof(kAdded));
    assert(Be32(*out, kJumpRead) == kReadNew && Be32(*out, kJumpSlot) == kSlotNew && Be32(*out, kDashLoad) == kLoadNew);
    assert(Be32(*out, kConstCount) == kCountNew);
    // the new constants sit where the old table ended; the rest is the old file moved by 20 bytes
    assert(out->compare(kConstEnd, sizeof(kAdded), reinterpret_cast<const char*>(kAdded), sizeof(kAdded)) == 0);
    assert(out->compare(kConstEnd + sizeof(kAdded), std::string::npos, in, kConstEnd, std::string::npos) == 0);
    // nothing else before the insert changed
    std::size_t diff = 0;
    for (std::size_t i = 0; i < kConstEnd; ++i) diff += (*out)[i] != in[i];
    assert(diff == 7);  // the read pair (3 + 2 bytes), the SpEffect number and the count
    // the read pair becomes LOADK R2, K152 (13.0) twice; the SpEffect load LOADK R2, K153 (391.0)
    assert(kReadNew == kSlotNew && (kReadNew >> 25) == (kLoadOld >> 25) && ((kReadNew >> 8) & 0x1ffff) == kCountOld);
    assert((kReadNew & 0xff) == (kReadOld & 0xff));  // the same register
    assert((kLoadNew >> 25) == (kLoadOld >> 25) && ((kLoadNew >> 8) & 0x1ffff) == kCountOld + 1);
    // a changed script is refused (already changed: the words differ; another file: the size)
    assert(!Patch(*out, &why) && !why.empty());
    std::string other = in;
    PutBe32(other, kJumpRead, 0xb6004e02);
    assert(!Patch(other, &why));
    assert(!Patch(in.substr(0, in.size() - 1), &why));
}

void Text() {
    const std::string in = "    if x then\n    elseif " + std::string(kTextOld) +
                           " then\n        act(ResetBufferedInputs)\n    elseif env(ActionRequest, Arm_Rolling) == TRUE and "
                           "env(GetStamina) > 0 then\n";
    std::string why;
    const auto out = Patch(in, &why);
    assert(out);
    assert(out->find(kTextNew) != std::string::npos && out->find(kTextOld) == std::string::npos);
    // the roll keeps the roll button
    assert(out->find("elseif env(ActionRequest, Arm_Rolling) == TRUE and env(GetStamina) > 0 then") != std::string::npos);
    assert(out->size() + std::string_view("Rolling").size() - std::string_view("L3").size() == in.size());
    // refused: no test (already changed), or two
    assert(!Patch(*out, &why) && why.find("no dash-jump") != std::string::npos);
    assert(!Patch(in + in, &why) && why.find("more than one") != std::string::npos);
}


// ---- The shape route on made-up compiled scripts (no game bytes): a type table, a main chunk and one child that holds
// the dash-jump test in the 1.09 shape. ----
struct Script {
    std::string extra_type = "";   // one more type name: shifts every later offset
    int padding_consts = 0;        // nils before the test's constants: shifts every constant index
    int tests = 1;                 // children holding the test (0, 1 or 2)
    bool with_390 = true;          // the 390 load present
};

void Put32(std::string& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b += char(v >> (24 - 8 * i));
}
void PutString(std::string& b, std::string_view s) {
    b += char(4);
    Put32(b, 0);
    Put32(b, std::uint32_t(s.size() + 1));
    b += s;
    b += '\0';
}
void PutNumber(std::string& b, float f) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof bits);
    b += char(3);
    Put32(b, bits);
}
std::uint32_t Word(std::uint32_t op, std::uint32_t k, std::uint32_t a) { return op << 25 | k << 8 | a; }

void PutFunction(std::string& b, const std::vector<std::uint32_t>& code, const std::vector<std::string>& ks, int children) {
    b += std::string(4 + 4, '\0');
    b += char(2);
    Put32(b, 8);
    Put32(b, 0);
    Put32(b, std::uint32_t(code.size()));
    b += std::string((4 - b.size() % 4) % 4, '\x5f');  // the loader aligns code to a 4-byte file offset
    for (std::uint32_t w : code) Put32(b, w);
    Put32(b, std::uint32_t(ks.size()));
    for (const std::string& k : ks) b += k;
    Put32(b, 0);  // no debug info
    Put32(b, std::uint32_t(children));
}

std::string Build(const Script& s) {
    std::string b("\x1bLuaQ\x0e\x00\x04\x08\x04\x04\x00\x03\x00", 14);
    const std::vector<std::string> names = s.extra_type.empty() ? std::vector<std::string>{"TNIL"}
                                                                : std::vector<std::string>{"TNIL", s.extra_type};
    Put32(b, std::uint32_t(names.size()));
    for (std::size_t i = 0; i < names.size(); ++i) {
        Put32(b, std::uint32_t(i));
        Put32(b, std::uint32_t(names[i].size() + 1));
        b += names[i];
        b += '\0';
    }
    PutFunction(b, {Word(30, 0, 0)}, {}, s.tests);
    for (int t = 0; t < s.tests; ++t) {
        std::vector<std::string> ks(std::size_t(s.padding_consts), std::string(1, '\0'));
        const auto add = [&](auto put) { std::string k; put(k); ks.push_back(k); return std::uint32_t(ks.size() - 1); };
        const std::uint32_t kact = add([](std::string& k) { PutString(k, kKeyAction); });
        const std::uint32_t kroll = add([](std::string& k) { PutString(k, "Arm_Rolling"); });
        add([](std::string& k) { k = std::string(1, '\0'); });  // its slot
        const std::uint32_t ksp = add([](std::string& k) { PutString(k, kKeySpEffect); });
        const std::uint32_t k390 = add([&](std::string& k) { PutNumber(k, s.with_390 ? 390.0f : 150.0f); });
        const std::uint32_t kjump = add([](std::string& k) { PutString(k, "W_Jump"); });
        PutFunction(b, {Word(25, kact, 1), Word(91, kroll, 2), Word(76, kroll + 1, 20), Word(2, 0, 0),
                        Word(25, ksp, 1), Word(25, k390, 2), Word(2, 0, 0), Word(25, kjump, 1), Word(9, 0, 0)},
                    ks, 0);
    }
    b += std::string("\0\0\0\x01\0\0\0\0\0\0\0\0", 12);
    return b;
}

void Shape() {
    for (const Script& s : {Script{}, Script{"TSHIFTED", 0}, Script{"", 300}, Script{"TX", 7}}) {
        const std::string in = Build(s);
        const Walk w(in);
        assert(w.ok() && w.functions().size() == 2 && FindTests(w).size() == 1);
        std::string why;
        const auto out = Patch(in, &why);
        assert(out && why.empty());
        // 12 bytes more; the read pair is LOADK R2 13.0, the 390 load LOADK R2 391.0, at the new indices
        assert(out->size() == in.size() + 12);
        const Walk after(*out);
        assert(after.ok() && FindTests(after).empty());
        const Function& f = after.functions()[1];
        const std::uint32_t knew = std::uint32_t(s.padding_consts + 6);
        assert(f.ks.size() == knew + 4);
        assert(after.Word(f, 1) == Word(25, knew, 2) && after.Word(f, 2) == Word(25, knew, 2));
        assert(after.Word(f, 5) == Word(25, knew + 1, 2));
        assert(after.IsNumber(f, knew, 13.0f) && after.IsNumber(f, knew + 1, 391.0f));
        assert(after.Word(f, 4) == Word(25, std::uint32_t(s.padding_consts + 3), 1));  // the rest as it was
        assert(!Patch(*out, &why) && why.find("no dash-jump") != std::string::npos);  // already changed
    }
    std::string why;
    assert(!Patch(Build(Script{"", 0, 2}), &why) && why.find("more than one") != std::string::npos);
    assert(!Patch(Build(Script{"", 0, 0}), &why) && why.find("no dash-jump") != std::string::npos);
    assert(!Patch(Build(Script{"", 0, 1, false}), &why) && why.find("no dash-jump") != std::string::npos);
    // damaged files: cut short anywhere, or a byte after the end, never read past the file and are refused
    const std::string good = Build(Script{});
    for (std::size_t n = 0; n < good.size(); n += 7) assert(!Patch(good.substr(0, n), &why));
    assert(!Patch(good + "x", &why));
    std::string bad = good;
    bad[Walk(good).functions()[1].ks[0]] = char(9);  // an unknown constant type in the test's table
    assert(!Walk(bad).ok() && !Patch(bad, &why) && why.find("not laid out") != std::string::npos);
}

void TextWithKeys() {
    const std::string in = "elseif " + std::string(kTextOldKeys) + " then\n";
    std::string why;
    const auto out = Patch(in, &why);
    assert(out && *out == "elseif " + std::string(kTextNewKeys) + " then\n");
    assert(!Patch(in + std::string(kTextOld), &why) && why.find("more than one") != std::string::npos);
}

} // namespace

int main() {
    Bytecode();
    Text();
    Shape();
    TextWithKeys();
    std::puts("jump-l3-test: ok");
    return 0;
}
