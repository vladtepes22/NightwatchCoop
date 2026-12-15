// SPDX-License-Identifier: GPL-3.0-or-later
// Jump on L3 (start/jump_l3.h): the dash-jump test of the player script moves from the roll button to L3 while dashing,
// in the 1.09 bytecode and in a plain-text script; anything else is refused. No game file: a stand-in buffer holds the
// bytes the patch reads at their 1.09 offsets.
#include "start/jump_l3.h"

#include <cassert>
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

} // namespace

int main() {
    Bytecode();
    Text();
    std::puts("jump-l3-test: ok");
    return 0;
}
