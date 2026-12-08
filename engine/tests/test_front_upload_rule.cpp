// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of which texture uploads go ahead of the frame's commands
// (renderer_vulkan/front_upload_rule.h, BB_FRONT_UPLOADS) and of the small-GPU rule they share
// with the staging rings (renderer_vulkan/staging_prewarm.h).
#include <cassert>
#include <cstdio>
#include "gpu/shadps4/video_core/renderer_vulkan/front_upload_rule.h"
#include "gpu/shadps4/video_core/renderer_vulkan/staging_prewarm.h"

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
    TestOrderOfReasons();
    TestSwitch();
    TestSmallGpu();
    TestNames();
    std::puts("front-upload-rule-test: ok");
    return 0;
}
