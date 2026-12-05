// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdlib>

#include "bbport_stall_probe.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

void GpuProfiler::Init(const Instance& instance, Scheduler& scheduler) {
    const char* env = std::getenv("BB_GPU_PROFILE");
    if (!env || env[0] != '1' || instance_ptr) {
        return;
    }
    instance_ptr = new GpuProfiler(instance, scheduler);
}

GpuProfiler::GpuProfiler(const Instance& instance, Scheduler& scheduler_)
    : device{instance.GetDevice()}, scheduler{scheduler_} {
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eTimestamp,
        .queryCount = NumSlices * SliceQueries,
    };
    pool = Check<"create timestamp query pool">(device.createQueryPoolUnique(info));
    device.resetQueryPool(*pool, 0, NumSlices * SliceQueries);
    period_ns = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod;
    for (auto& k : keys) {
        k.reserve(SliceQueries);
    }
    std::printf("GPU profile: on (timestamp period %.2f ns)\n", period_ns);
}

void GpuProfiler::WriteTimestamp(u64 key) {
    if (held[slice] || used[slice] + 1 >= SliceQueries) {
        return; // the frame's slice is full: the rest of the frame goes to the last label
    }
    // Outside render passes: radv_CmdWriteTimestamp2 crashed inside some. Marks sit where a
    // pass, dispatch or submission ends anyway.
    scheduler.EndRendering();
    const u32 query = slice * SliceQueries + used[slice]++;
    keys[slice].push_back(key);
    current = key;
    scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
    });
}

void GpuProfiler::BeginFrame() {
    // Close the frame: one more timestamp without a label.
    if (!held[slice] && used[slice] > 0 && used[slice] < SliceQueries) {
        scheduler.EndRendering();
        const u32 query = slice * SliceQueries + used[slice]++;
        scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
            cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
        });
        pending[slice] = true;
    }
    slice = (slice + 1) % NumSlices;
    // The oldest slice, from four frames ago. Its results are read without waiting: during a
    // load frames pass with no submission, so its timestamps may not have reached the GPU yet
    // (waiting for them here stopped the GPU thread for good). Such a slice stays as it is,
    // unwritten, until they are there; that frame goes unmeasured.
    if (pending[slice] && !Collect(slice)) {
        held[slice] = true;
        ++skipped_frames;
        Print();
        return;
    }
    held[slice] = false;
    if (used[slice]) {
        device.resetQueryPool(*pool, slice * SliceQueries, used[slice]);
    }
    used[slice] = 0;
    keys[slice].clear();
    pending[slice] = false;
    begun_ns[slice] = BbStallProbe::ClockNs(); // after Collect read this slot's old frame
    Print();
}

bool GpuProfiler::Collect(u32 which) {
    const u32 count = used[which];
    std::vector<u64> stamps(count);
    const auto result = device.getQueryPoolResults(
        *pool, which * SliceQueries, count, count * sizeof(u64), stamps.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64);
    if (result != vk::Result::eSuccess) {
        return false; // eNotReady: not all of them executed yet
    }
    frame_ms.clear();
    double frame_total = 0;
    for (u32 i = 0; i + 1 < count; ++i) {
        const double ms = double(stamps[i + 1] - stamps[i]) * period_ns / 1e6;
        auto& total = totals[keys[which][i]];
        total.ms += ms;
        ++total.segments;
        auto& f = frame_ms[keys[which][i]];
        f.ms += ms;
        ++f.segments;
        frame_total += ms;
    }
    ++frames;
    NoteSpike(frame_total, which);
    return true;
}

// bbport: a frame whose GPU work runs 20 % over the running average names the labels that grew
// (frame ms vs each label's running average), so a periodic GPU spike shows its pass.
void GpuProfiler::NoteSpike(double frame_total, u32 which) {
    constexpr double Alpha = 0.02;
    const bool spike = avg_frame_ms > 0 && frame_total > avg_frame_ms * 1.2 && spike_reports < 400;
    if (spike) {
        std::vector<std::pair<double, u64>> grew;
        for (const auto& [key, f] : frame_ms) {
            const auto it = avg_ms.find(key);
            const double avg = it == avg_ms.end() ? 0.0 : it->second.ms;
            if (f.ms - avg > 0.1) {
                grew.emplace_back(f.ms - avg, key);
            }
        }
        std::ranges::sort(grew, [](const auto& a, const auto& b) { return a.first > b.first; });
        std::printf("GPU spike: %.2f ms vs %.2f ms average, %zu labels (%.0f average):", frame_total,
                    avg_frame_ms, frame_ms.size(), avg_labels);
        for (size_t i = 0; i < std::min<size_t>(grew.size(), 6); ++i) {
            const auto& f = frame_ms[grew[i].second];
            const auto it = avg_ms.find(grew[i].second);
            std::printf(" [+%.2f ms, %llu x (avg %.1f) %s]", grew[i].first,
                        static_cast<unsigned long long>(f.segments),
                        it == avg_ms.end() ? 0.0 : it->second.segments,
                        described[grew[i].second].substr(0, 90).c_str());
        }
        std::printf("\n");
        ++spike_reports;
        // The CPU side recorded this frame from its slice's start to the next one's (BB_STALL_PROBE_DUMP).
        const auto idle = std::ranges::find_if(frame_ms, [&](const auto& kv) {
            return described[kv.first].starts_with("(between submissions");
        });
        BbStallProbe::DumpGpuSpike(begun_ns[which] - 5'000'000, begun_ns[(which + 1) % NumSlices], frame_total,
                                   idle == frame_ms.end() ? 0.0 : idle->second.ms);
    }
    avg_frame_ms = avg_frame_ms > 0 ? avg_frame_ms + Alpha * (frame_total - avg_frame_ms) : frame_total;
    avg_labels += Alpha * (double(frame_ms.size()) - avg_labels);
    for (auto& [key, a] : avg_ms) {
        const auto it = frame_ms.find(key);
        a.ms += Alpha * ((it == frame_ms.end() ? 0.0 : it->second.ms) - a.ms);
        a.segments += Alpha * ((it == frame_ms.end() ? 0.0 : double(it->second.segments)) - a.segments);
    }
    for (const auto& [key, f] : frame_ms) {
        if (!avg_ms.contains(key)) {
            avg_ms.emplace(key, Average{f.ms * Alpha, double(f.segments) * Alpha});
        }
    }
}

void GpuProfiler::Print() {
    const auto now = std::chrono::steady_clock::now();
    if (now - window < std::chrono::seconds(5) || frames == 0) {
        return;
    }
    window = now;
    std::vector<std::pair<u64, Total>> sorted(totals.begin(), totals.end());
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    double sum = 0;
    for (const auto& [key, total] : sorted) {
        sum += total.ms;
    }
    std::printf("GPU profile: %.2f ms/frame over %llu frames, %zu labels (%llu frames not ready, skipped)\n",
                sum / frames, static_cast<unsigned long long>(frames), sorted.size(),
                static_cast<unsigned long long>(skipped_frames));
    skipped_frames = 0;
    // bbport: BB_GPU_PROFILE_TOP=<n> prints n labels (default 30; 0 = all).
    static const size_t top = [] {
        const char* env = std::getenv("BB_GPU_PROFILE_TOP");
        const size_t n = env ? std::strtoull(env, nullptr, 10) : 30;
        return n ? n : SIZE_MAX;
    }();
    for (size_t i = 0; i < std::min<size_t>(sorted.size(), top); ++i) {
        const auto& [key, total] = sorted[i];
        std::printf("  %6.3f ms/frame %5.1f/frame  %s\n", total.ms / frames,
                    double(total.segments) / frames, described[key].c_str());
    }
    totals.clear();
    frames = 0;
}

} // namespace Vulkan
