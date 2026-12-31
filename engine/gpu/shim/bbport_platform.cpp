// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef _WIN32
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <windows.h>
#include <psapi.h>
#include "bbport_platform.h"
#include "bbport_threads.h"
#include "bbport_main_core_rules.h"
#include "../../src/runtime_logdrain.h"

namespace BbPlatform {

static std::uint64_t FileTimeUs(const FILETIME& t) {
    return ((std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10;
}

bool GetUsage(bool thread, Usage& out) {
    FILETIME creation, exit, kernel, user;
    const BOOL ok = thread ? GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)
                           : GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
    if (!ok) {
        return false;
    }
    out = {};
    out.user_us = FileTimeUs(user);
    out.sys_us = FileTimeUs(kernel);
    if (!thread) {
        PROCESS_MEMORY_COUNTERS counters{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
            out.minor_faults = counters.PageFaultCount;
        }
    }
    return true;
}

bool GetMemory(Memory& out) {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                              sizeof(counters)) ||
        !GlobalMemoryStatusEx(&status)) {
        return false;
    }
    out.private_bytes = counters.PrivateUsage;
    out.working_set = counters.WorkingSetSize;
    out.peak_working_set = counters.PeakWorkingSetSize;
    out.free_phys = status.ullAvailPhys;
    out.total_phys = status.ullTotalPhys;
    out.commit_left = status.ullAvailPageFile;
    return true;
}

bool GetMemoryBreakdown(MemoryBreakdown& out) {
    // What kind of memory a page belongs to, by its whole allocation. Not VirtualQuery: it walks every page of a mapped
    // region under the address space lock, and the game's threads wait on it for their page protections (0.2 s for 10 GiB
    // mapped, a 25-37 ms frame at the first report). Windows 10 1607 on.
    using QueryFn = BOOL(WINAPI*)(HANDLE, const VOID*, WIN32_MEMORY_INFORMATION_CLASS, PVOID, SIZE_T, PSIZE_T);
    static const auto query = reinterpret_cast<QueryFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "QueryVirtualMemoryInformation")));
    if (!query) return false;
    std::vector<ULONG_PTR> buffer(1 << 20);
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (QueryWorkingSet(GetCurrentProcess(), buffer.data(), DWORD(buffer.size() * sizeof(ULONG_PTR)))) break;
        if (GetLastError() != ERROR_BAD_LENGTH) return false;
        buffer.resize(buffer.front() + 4096 + buffer.size());
        if (attempt == 3) return false;
    }
    const std::size_t count = std::min<std::size_t>(buffer.front(), buffer.size() - 1);
    std::vector<std::uint64_t> pages;
    pages.reserve(count);
    std::uint64_t shared = 0;
    for (std::size_t i = 1; i <= count; ++i) {
        const auto& info = reinterpret_cast<const PSAPI_WORKING_SET_BLOCK&>(buffer[i]);
        pages.push_back(std::uint64_t(info.VirtualPage) << 12);
        shared += info.Shared ? 4096 : 0;
    }
    std::sort(pages.begin(), pages.end());
    constexpr std::uint64_t kGameMin = 0x1000000000ull, kGameMax = 0x1000000000ull * 16;
    WIN32_MEMORY_REGION_INFORMATION region{};
    std::uint64_t region_end = 0;
    for (const std::uint64_t page : pages) {
        if (page >= region_end) {
            if (!query(GetCurrentProcess(), reinterpret_cast<void*>(page), MemoryRegionInfo, &region, sizeof region, nullptr))
                continue; // freed since the list was made
            region_end = std::uint64_t(region.AllocationBase) + region.RegionSize;
        }
        if (region.MappedImage) out.images += 4096;
        else if (!region.Private) (page >= kGameMin && page < kGameMax ? out.game_pool : out.mapped) += 4096;
        else out.priv += 4096;
    }
    out.shared = shared;
    return true;
}

std::uint32_t CurrentThreadId() {
    return static_cast<std::uint32_t>(GetCurrentThreadId());
}

int ThreadCpuClock() {
    HANDLE handle = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle,
                         THREAD_QUERY_LIMITED_INFORMATION, FALSE, 0)) {
        return -1;
    }
    return static_cast<int>(reinterpret_cast<std::intptr_t>(handle));
}

std::uint64_t ReadThreadCpuClockNs(int clock) {
    FILETIME creation, exit, kernel, user;
    const HANDLE handle = reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(clock));
    if (!GetThreadTimes(handle, &creation, &exit, &kernel, &user)) {
        return 0;
    }
    return (FileTimeUs(kernel) + FileTimeUs(user)) * 1000;
}

void DescribeAddress(const void* address, char* out, std::size_t size) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module) &&
        GetModuleFileNameA(module, name, sizeof(name))) {
        std::snprintf(out, size, "%s+0x%llx", name,
                      static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(address) -
                                                      reinterpret_cast<std::uintptr_t>(module)));
        return;
    }
    std::snprintf(out, size, "%p", address);
}

std::size_t CaptureStack(void** frames, std::size_t count) {
    return CaptureStackBackTrace(0, static_cast<DWORD>(count), frames, nullptr);
}

bool ReadProcessMemory(const void* source, void* destination, std::size_t size) {
    SIZE_T read = 0;
    return ::ReadProcessMemory(GetCurrentProcess(), source, destination, size, &read) && read == size;
}

void TerminateProcessNow(unsigned code) {
    std::fflush(nullptr);
    runtime_logdrain_flush(3000);
    TerminateProcess(GetCurrentProcess(), code);
    _exit(static_cast<int>(code));
}

}

namespace BbThreads {

unsigned Available() {
    DWORD_PTR process = 0, system = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process, &system) && process) {
        return std::max(1, std::popcount(static_cast<unsigned long long>(process)));
    }
    return std::max(1u, std::thread::hardware_concurrency());
}

void MakeBackground() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_IDLE);
}

namespace {
bool Raising() {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GPU_THREAD_PRIORITY");
        return !(env && env[0] == '0');
    }();
    return enabled;
}
}

void MakeCritical(bool bulk) {
    if (Raising() && (!bulk || Available() >= 16)) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
}

unsigned CapSpinUs(unsigned wanted) {
    return Raising() && Available() < 16 ? std::min(wanted, 50u) : wanted;
}

// bbport: BB_MAIN_CORE (bbport_main_core_rules.h). 1: the game's main thread gets one fast core
// of its own (both SMT siblings) and every other thread of the process the rest, as the process's
// default CPU sets (helpers, guest threads and driver threads alike; a thread with an affinity
// mask of its own keeps it). 2: the same and the main thread above normal priority, like the GPU
// threads (MakeCritical). 0 off. On by default (1); nothing on CPUs with one core type, more than one
// processor group, or when an API fails.
void AttachMainCore() {
    const char* env = std::getenv("BB_MAIN_CORE");
    const int mode = env ? std::atoi(env) : 1; // default 1 (3 Dec 2026: +2.0 % over 14 places on a Zen 5 + 5c laptop, none slower; nothing on one core type)
    if (mode <= 0) {
        return;
    }
    std::vector<BbMainCore::CpuSet> sets;
    ULONG length = 0;
    GetSystemCpuSetInformation(nullptr, 0, &length, nullptr, 0);
    std::vector<unsigned char> buffer(length);
    if (length == 0 ||
        !GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()),
                                    length, &length, nullptr, 0)) {
        std::printf("Main core: BB_MAIN_CORE=%d, CPU sets unavailable (error %lu), unchanged\n", mode,
                    GetLastError());
        return;
    }
    DWORD_PTR process_mask = 0, system_mask = 0;
    const bool masked = GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask) &&
                        process_mask != 0;
    for (ULONG offset = 0; offset + sizeof(DWORD) * 2 <= length;) {
        const auto* info = reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + offset);
        if (info->Size == 0) {
            break;
        }
        if (info->Type == CpuSetInformation) {
            const auto& c = info->CpuSet;
            BbMainCore::CpuSet s;
            s.id = c.Id;
            s.group = c.Group;
            s.logical = c.LogicalProcessorIndex;
            s.core = c.CoreIndex;
            s.efficiency = c.EfficiencyClass;
            s.scheduling = c.SchedulingClass;
            s.allowed = !masked || c.Group != 0 || c.LogicalProcessorIndex >= 64 ||
                        ((process_mask >> c.LogicalProcessorIndex) & 1) != 0;
            sets.push_back(s);
        }
        offset += info->Size;
    }
    const BbMainCore::Pick pick = BbMainCore::Choose(sets);
    if (!pick.ok) {
        std::printf("Main core: BB_MAIN_CORE=%d, %s (%zu logical processors, %u core types), unchanged\n",
                    mode, pick.reason, sets.size(), pick.classes);
        return;
    }
    if (!SetProcessDefaultCpuSets(GetCurrentProcess(), reinterpret_cast<const ULONG*>(pick.other_ids.data()),
                                  static_cast<ULONG>(pick.other_ids.size()))) {
        std::printf("Main core: BB_MAIN_CORE=%d, process CPU sets refused (error %lu), unchanged\n", mode,
                    GetLastError());
        return;
    }
    if (!SetThreadSelectedCpuSets(GetCurrentThread(), reinterpret_cast<const ULONG*>(pick.main_ids.data()),
                                  static_cast<ULONG>(pick.main_ids.size()))) {
        const DWORD error = GetLastError();
        SetProcessDefaultCpuSets(GetCurrentProcess(), nullptr, 0);
        std::printf("Main core: BB_MAIN_CORE=%d, main thread CPU sets refused (error %lu), unchanged\n",
                    mode, error);
        return;
    }
    const bool raised = mode >= 2 && SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    std::printf("Main core: BB_MAIN_CORE=%d, main thread on core %u (group %u, efficiency class %u of %u "
                "types, %u fast cores; CPU sets",
                mode, pick.core, pick.group, pick.efficiency, pick.classes, pick.fast_cores);
    for (const auto id : pick.main_ids) {
        std::printf(" %u", id);
    }
    std::printf("), the other threads on the other %zu logical processors; priority %s\n",
                pick.other_ids.size(), raised ? "above normal" : "normal");
    std::fflush(stdout);
}

}

extern "C" void bbport_main_core_attach(void) {
    BbThreads::AttachMainCore();
}
#endif
