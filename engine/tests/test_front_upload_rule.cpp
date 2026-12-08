// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of which texture uploads go ahead of the frame's commands
// (renderer_vulkan/front_upload_rule.h, BB_FRONT_UPLOADS) and of the small-GPU rule they share
// with the staging rings (renderer_vulkan/staging_prewarm.h).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include "gpu/shadps4/video_core/renderer_vulkan/front_upload_rule.h"
#include "gpu/shadps4/video_core/renderer_vulkan/staging_prewarm.h"
#include "gpu/shadps4/video_core/renderer_vulkan/written_ranges.h"

using namespace Vulkan::FrontUpload;
namespace Prewarm = Vulkan::StagingPrewarm;

namespace {

/// A new plain texture read from CPU staging: goes ahead.
Inputs Plain() {
    Inputs in{};
    in.enabled = true;
    in.has_backing = true;
    in.samples_match = true;
    in.undefined_layout = true;
    in.no_subresource_states = true;
    in.source = Source::CpuStaging;
    return in;
}

void TestPlainGoesAhead() {
    assert(Decide(Plain()) == Refusal::None);
    Inputs chunk = Plain();
    chunk.source = Source::GuestChunk;
    assert(Decide(chunk) == Refusal::None);
}

void TestEachConditionAloneRefuses() {
    const auto refused = [](auto change, Refusal expected) {
        Inputs in = Plain();
        change(in);
        assert(Decide(in) == expected);
    };
    refused([](Inputs& in) { in.enabled = false; }, Refusal::Off);
    refused([](Inputs& in) { in.has_backing = false; }, Refusal::State);
    refused([](Inputs& in) { in.samples_match = false; }, Refusal::State);
    refused([](Inputs& in) { in.undefined_layout = false; }, Refusal::State);
    refused([](Inputs& in) { in.no_subresource_states = false; }, Refusal::State);
    refused([](Inputs& in) { in.gpu_modified = true; }, Refusal::Flags);
    refused([](Inputs& in) { in.gpu_dirty = true; }, Refusal::Flags);
    refused([](Inputs& in) { in.maybe_gpu_dirty = true; }, Refusal::Flags);
    refused([](Inputs& in) { in.render_target = true; }, Refusal::Usage);
    refused([](Inputs& in) { in.depth_target = true; }, Refusal::Usage);
    refused([](Inputs& in) { in.storage = true; }, Refusal::Usage);
    refused([](Inputs& in) { in.vo_surface = true; }, Refusal::Usage);
    refused([](Inputs& in) { in.scene_proxy = true; }, Refusal::Usage);
    refused([](Inputs& in) { in.source = Source::Other; }, Refusal::Source);
    refused([](Inputs& in) { in.region_gpu_modified = true; }, Refusal::GpuWritten);
    refused([](Inputs& in) { in.written_this_submission = true; }, Refusal::GpuWritten);
    refused([](Inputs& in) { in.guest_written_this_submission = true; }, Refusal::GpuWritten);
}

void TestAliasWrite() {
    // A write in place through the arena earlier in the submission, then a new texture over the
    // same memory read through its guest chunk buffer: the chunk buffer has no written range,
    // the guest address does.
    Inputs in = Plain();
    in.source = Source::GuestChunk;
    in.written_this_submission = false;
    in.guest_written_this_submission = true;
    assert(Decide(in) == Refusal::GpuWritten);
}

void TestWrittenRanges() {
    using Vulkan::WrittenRanges;
    constexpr std::uint64_t A = 1, B = 2;
    WrittenRanges table;
    assert(!table.Written(A, 0, 100, 5)); // nothing noted
    table.Note(A, 100, 200, 5);
    assert(table.Written(A, 150, 160, 5));
    assert(table.Written(A, 50, 101, 5));  // overlaps the first byte
    assert(table.Written(A, 199, 300, 5)); // overlaps the last byte
    assert(!table.Written(A, 0, 100, 5));  // ends where the write starts
    assert(!table.Written(A, 200, 300, 5)); // starts where the write ends
    assert(!table.Written(B, 100, 200, 5)); // another buffer
    // A write continuing the last one merges with it.
    table.Note(A, 200, 300, 5);
    assert(table.Written(A, 250, 260, 5));
    table.Note(A, 400, 500, 5);
    assert(!table.Written(A, 300, 400, 5));
    assert(table.Written(A, 450, 451, 5));
    // Another submission: earlier notes do not count, and a note starts the table again.
    assert(!table.Written(A, 150, 160, 6));
    table.Note(B, 0, 10, 6);
    assert(!table.Written(A, 150, 160, 6));
    assert(table.Written(B, 5, 6, 6));
    assert(!table.Written(B, 5, 6, 5)); // the old submission's question after the reset
    // Past Max notes in a submission every range counts as written.
    WrittenRanges full;
    for (std::uint64_t i = 0; i < WrittenRanges::Max; ++i) {
        full.Note(A, i * 16, i * 16 + 8, 7); // gaps: no merging
    }
    assert(!full.Written(B, 0, 8, 7));
    full.Note(A, 1u << 30, (1u << 30) + 8, 7);
    assert(full.Written(B, 0, 8, 7));
    assert(!full.Written(B, 0, 8, 8)); // not for another submission
    full.Note(B, 0, 8, 8);
    assert(!full.Written(A, 0, 8, 8)); // reset by the new tick
}

void TestOrderOfReasons() {
    // The first failing group names the refusal; the image checks need no source.
    Inputs in = Plain();
    in.undefined_layout = false;
    in.gpu_modified = true;
    in.storage = true;
    in.source = Source::Other;
    assert(Decide(in) == Refusal::State);
    assert(DecideImage(in) == Refusal::State);
    in.undefined_layout = true;
    assert(Decide(in) == Refusal::Flags);
    in.gpu_modified = false;
    assert(Decide(in) == Refusal::Usage);
    in.storage = false;
    assert(DecideImage(in) == Refusal::None);
    assert(Decide(in) == Refusal::Source);
    // A source the GPU fills is refused before the written checks are even read.
    in.region_gpu_modified = true;
    assert(Decide(in) == Refusal::Source);
}

void TestSwitch() {
    assert(Enabled(nullptr, false));
    assert(!Enabled(nullptr, true));
    assert(Enabled("", false));
    assert(!Enabled("", true));
    assert(!Enabled("0", false));
    assert(!Enabled("0", true));
    assert(Enabled("1", true)); // forced on a small GPU, as Supermedo's
    assert(Enabled("1", false));
    assert(Enabled("on", true));
    assert(Enabled("yes", true));
    for (const char* off : {"0", "00", "off", "false", "no"}) {
        assert(!Enabled(off, false));
        assert(!Enabled(off, true));
    }
    assert(Enabled("offx", true)); // only the whole word counts
}

void TestSmallGpu() {
    Prewarm::Machine machine{};
    machine.vram_bytes = 8 * Prewarm::GiB;
    assert(!Prewarm::IsSmallGpu(machine));
    machine.vram_bytes = 7 * Prewarm::GiB;
    assert(!Prewarm::IsSmallGpu(machine));
    machine.vram_bytes = 7 * Prewarm::GiB - 1;
    assert(Prewarm::IsSmallGpu(machine));
    machine.vram_bytes = 6 * Prewarm::GiB;
    assert(Prewarm::IsSmallGpu(machine));
    machine.vram_bytes = 16 * Prewarm::GiB;
    machine.integrated = true;
    assert(Prewarm::IsSmallGpu(machine));
}

void TestNames() {
    assert(RefusalName(Refusal::None)[0] == 't');
    assert(RefusalName(Refusal::GpuWritten)[0] == 'G');
}

} // namespace

int main() {
    TestPlainGoesAhead();
    TestEachConditionAloneRefuses();
    TestAliasWrite();
    TestWrittenRanges();
    TestOrderOfReasons();
    TestSwitch();
    TestSmallGpu();
    TestNames();
    std::puts("front-upload-rule-test: ok");
    return 0;
}
