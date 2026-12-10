// SPDX-License-Identifier: GPL-2.0-or-later
// SharedMemoryBarrierPass: a branch on a LocalInvocationId component of a size-1 workgroup
// dimension is not divergent (upstream shadPS4 08225c2b3 via Supermedo 1a4ba07ad, Nightwatch
// 4fc6937c), and workgroups that are not one wave keep their LDS order with subgroup barriers.
// No GPU needed.
#include <array>
#include <cstdio>
#include <cstdlib>
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/passes/ir_passes.h"
#include "shader_recompiler/profile.h"
#undef NDEBUG
#include <cassert>

using namespace Shader;

namespace {

u32 Count(const IR::Block& block, IR::Opcode op) {
    u32 n = 0;
    for (const IR::Inst& inst : block.Instructions()) {
        n += inst.GetOpcode() == op;
    }
    return n;
}

bool StartsWith(const IR::Block& block, IR::Opcode op) {
    for (const IR::Inst& inst : block.Instructions()) {
        if (inst.GetOpcode() == IR::Opcode::Phi) {
            continue;
        }
        return inst.GetOpcode() == op;
    }
    return false;
}

struct Result {
    bool merge_barrier_at_start; // a divergent branch: the merge block starts with a barrier
    u32 body_barriers;           // the branch body kept its own (non-divergent) barriers
    u32 subgroup_barriers;       // all blocks together
};

// entry: if (LocalInvocationId.<comp> == 0) { write shared; read shared } ; merge: read shared
Result Run(u32 comp, std::array<u32, 3> wg_size, bool needs_lds_barriers) {
    Info info{};
    info.hw_stage = HwStage::Compute;
    info.sw_stage = SwStage::Compute;
    RuntimeInfo runtime{};
    runtime.Initialize(info.hw_stage, info.sw_stage);
    runtime.hw.cs.workgroup_size = wg_size;
    runtime.hw.cs.shared_memory_size = 256;
    Common::ObjectPool<IR::Inst> pool;
    IR::Block entry(pool), body(pool), merge(pool);
    IR::IREmitter e(entry);
    const IR::U1 cond = e.IEqual(e.GetAttributeU32(IR::Attribute::LocalInvocationId, comp),
                                 e.Imm32(0u));
    IR::IREmitter b(body);
    b.WriteShared(32, b.Imm32(1u), b.Imm32(0u));
    (void)b.LoadShared(32, false, b.Imm32(0u));
    IR::IREmitter m(merge);
    (void)m.LoadShared(32, false, m.Imm32(4u));
    m.Epilogue(); // the pass puts its trailing barrier before the last instruction
    IR::Program program(info);
    program.blocks = {&entry, &body, &merge};
    using T = IR::AbstractSyntaxNode::Type;
    IR::AbstractSyntaxNode n{};
    n.type = T::Block; n.data.block = &entry; program.syntax_list.push_back(n);
    n = {}; n.type = T::If; n.data.if_node = {cond, &body, &merge}; program.syntax_list.push_back(n);
    n = {}; n.type = T::Block; n.data.block = &body; program.syntax_list.push_back(n);
    n = {}; n.type = T::EndIf; n.data.end_if.merge = &merge; program.syntax_list.push_back(n);
    n = {}; n.type = T::Block; n.data.block = &merge; program.syntax_list.push_back(n);
    n = {}; n.type = T::Return; program.syntax_list.push_back(n);
    Profile profile{};
    profile.needs_lds_barriers = needs_lds_barriers;
    Optimization::SharedMemoryBarrierPass(program, runtime, profile);
    return {StartsWith(merge, IR::Opcode::Barrier), Count(body, IR::Opcode::Barrier),
            Count(entry, IR::Opcode::SubgroupBarrier) + Count(body, IR::Opcode::SubgroupBarrier) +
                Count(merge, IR::Opcode::SubgroupBarrier)};
}

} // namespace

int main() {
    // 64x1x1 (one wave): branching on y or z cannot diverge, on x it can.
    Result r = Run(0, {64, 1, 1}, true);
    assert(r.merge_barrier_at_start && r.body_barriers == 0);
    r = Run(1, {64, 1, 1}, true);
    assert(!r.merge_barrier_at_start && r.body_barriers >= 1);
    r = Run(2, {64, 1, 1}, true);
    assert(!r.merge_barrier_at_start && r.body_barriers >= 1);
    // 8x8x1: y has 8 lanes, so it still diverges; z does not.
    r = Run(1, {8, 8, 1}, true);
    assert(r.merge_barrier_at_start && r.body_barriers == 0);
    r = Run(2, {8, 8, 1}, true);
    assert(!r.merge_barrier_at_start && r.body_barriers >= 1);
    // A workgroup that is not one wave: subgroup memory barriers only, no execution barrier.
    r = Run(0, {128, 1, 1}, true);
    assert(!r.merge_barrier_at_start && r.subgroup_barriers >= 1);
    r = Run(0, {64, 1, 1}, false);
    assert(!r.merge_barrier_at_start && r.subgroup_barriers >= 1);
    std::puts("lds barrier test passed");
    return 0;
}
