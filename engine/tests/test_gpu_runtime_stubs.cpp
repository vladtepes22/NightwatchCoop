// SPDX-License-Identifier: GPL-2.0-or-later
#include <cstdlib>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <setjmp.h>
#ifdef _WIN32
struct alignas(16) RuntimeRecoverBuf {
    unsigned char registers[256];
};
#else
typedef sigjmp_buf RuntimeRecoverBuf;
#endif
extern "C" {
void* runtime_low_map(size_t, int) { return nullptr; }
int runtime_file_mount(const char*, const char*) { return -1; }
void runtime_file_unmount(const char*) {}
void runtime_file_io_stats(uint64_t* opens, uint64_t* reads, uint64_t* bytes, uint64_t* read_ns) {
    if (opens) *opens = 0;
    if (reads) *reads = 0;
    if (bytes) *bytes = 0;
    if (read_ns) *read_ns = 0;
}
size_t runtime_file_recent_opens(char (*)[120], uint64_t*, size_t) { return 0; }  // visy 0.8.3: bbport_load_trace watchdog
const char* runtime_file_damaged(void) { return nullptr; }  // bbport_overlay's incomplete game copy note
int (*runtime_file_redirect)(const char*, char*, size_t) = nullptr;
__thread RuntimeRecoverBuf* runtime_fault_recover = nullptr;
int runtime_setjmp(RuntimeRecoverBuf*) { return 0; }
[[noreturn]] void runtime_longjmp(RuntimeRecoverBuf*) { std::abort(); }
uint32_t runtime_disabled_optimizations = 0;
uint64_t runtime_experiment_bits = 0;
uint64_t runtime_tsc_frequency() { return 1000000000; }
int runtime_file_translate(const char*, char*, size_t) { std::abort(); }
uint64_t runtime_memory_clamp(uintptr_t, uint64_t) { std::abort(); }
uint64_t runtime_process_time_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int runtime_memory_region(uintptr_t, uintptr_t*, uintptr_t*, int*) { std::abort(); }
void runtime_memory_set_gpu_hooks(void (*)(uintptr_t, uint64_t),
    void (*)(uintptr_t, uint64_t), void (*)(uintptr_t, uint64_t)) { std::abort(); }
void runtime_thread_attach_host(const char*) {}
void runtime_win_set_thread_name(const char*) {}  // visy 0.8.1 load profiler / parts budget threads
int32_t runtime_thread_spawn(void**, void* (*)(void*), void*, uint64_t, const char*) { std::abort(); }
int32_t runtime_thread_join_spawned(void*, void**) { std::abort(); }
void runtime_memory_gpu_protect(uintptr_t, uint64_t, int, int) { std::abort(); }
void runtime_restart() { std::abort(); }
uint64_t runtime_process_time_counter() { return runtime_process_time_us() * 1000; }
int32_t* runtime_errno() { std::abort(); }
int runtime_memory_write_backing(uintptr_t, const void*, uint64_t) { std::abort(); }
void runtime_memory_read_backing(uintptr_t, void*, uint64_t) { std::abort(); }
const uint64_t* runtime_memory_generation() { static const uint64_t generation = 0; return &generation; }
void runtime_memory_note_write(uintptr_t, uint64_t) { std::abort(); }
void runtime_memory_set_note_write_hook(void (*)(uintptr_t, uint64_t)) {}
void runtime_memory_set_cpu_write_hook(void (*)(uintptr_t, uint64_t)) {}
void runtime_memory_set_write_watch(uintptr_t, uint64_t, int) { std::abort(); }
int runtime_memory_restore_access(void*, uintptr_t, int) { return 0; }
void runtime_memory_set_guest_chunk_allocator(int (*)(uint64_t, uint64_t)) {}
void runtime_memory_set_guest_chunk_whole(int) {}
unsigned char* runtime_memory_backing(uint64_t* direct_size) {
    *direct_size = 0;
    return nullptr;
}
#ifdef _WIN32
int win_mem_commit(uint64_t, uint64_t) { return 0; }
#endif
int runtime_memory_vma_info(uintptr_t, int*, int*, uintptr_t*) { std::abort(); }
int runtime_memory_direct_phys(uintptr_t, uint64_t*, uintptr_t*) { std::abort(); }
void runtime_wait_report(double) {}
void runtime_sleep_stats(uint64_t* calls, uint64_t* ns) { *calls = 0; *ns = 0; }
uint64_t runtime_heap_growths() { return 0; }
// The party layer (gpu/shim/party) is in the GPU library too; renderer tests never start a party.
__attribute__((sysv_abi)) void restore_guest_fs(void) {}
const char* runtime_file_user_dir(void) { return nullptr; }
int runtime_ime_dialog_count(void) { return 0; }
uint32_t runtime_pad_cross_presses(void) { return 0; }
void runtime_pad_director_press(uint32_t) {}
void runtime_pad_director_sticks(int, int, int, int) {}
void runtime_pad_director_mask(uint32_t) {}
void runtime_logdrain_flush(unsigned) {}
uint32_t runtime_pad_last_buttons(void) { return 0; }
double runtime_pad_confirm_press_age(void) { return 1e9; }
int runtime_guest_mutex_acquire(void**, uint64_t, uint64_t* waited_us) { if (waited_us) *waited_us = 0; return 3; }  // no guest mutexes here
void runtime_guest_mutex_release(void**) {}
int runtime_memory_is_mapped(uintptr_t, uint64_t) { return 0; }  // no guest memory in renderer tests (bbport_crash_guards)  // bbport_hifps: no pad, no recent press
uint32_t runtime_pad_last_left(void) { return 0x8080u; }
void runtime_audio_play(const float*, int, float, float) {}  // no audio in renderer tests (party/sounds.cpp)
void runtime_audio_set_mod_level(float (*)(void)) {}
// Weak: bb-shader-lab (Lantern 0.9.37 beta 9) defines these four itself.
__attribute__((weak)) int runtime_pad_type(void) { return 0; }
__attribute__((weak)) int runtime_pad_button(uint32_t, int) { return 0; }
__attribute__((weak)) void runtime_blocked_report(void) {}
// Weak: the Settings screen's Controller Buttons (src/runtime_pad.c); bb-shader-lab defines them itself.
__attribute__((weak)) int runtime_pad_remap_rows(void) { return 0; }
__attribute__((weak)) int runtime_pad_default_button(uint32_t, int) { return -1; }
__attribute__((weak)) int runtime_pad_remap_buttons(int, int*, int) { return 0; }
__attribute__((weak)) void runtime_pad_remap_describe(int, char* out, size_t size) { if (out && size) out[0] = 0; }
__attribute__((weak)) void runtime_pad_remap_capture(int) {}
__attribute__((weak)) int runtime_pad_remap_capturing(void) { return -1; }
__attribute__((weak)) int runtime_pad_remap_blocking(void) { return 0; }
__attribute__((weak)) void runtime_pad_remap_defaults(void) {}
__attribute__((weak)) uint64_t runtime_pad_remap_serial(void) { return 0; }
__attribute__((weak)) int runtime_pad_remap_ini(int, char*, size_t, char*, size_t) { return 0; }
[[noreturn]] __attribute__((weak)) void runtime_thread_exit(void*) { std::abort(); }
void runtime_relaunch(int) { std::abort(); }
int runtime_savedata_mount_count(void) { return 0; }
struct SavePolicyCheck;
int runtime_savepolicy_check(const char*, const char*, int, SavePolicyCheck*) { return -1; }
const char* runtime_savepolicy_dir(void) { return "savedata"; }
const char* runtime_symbol(const char*) { return nullptr; }
int runtime_win_thread_name(uint32_t, char*, size_t) { return 0; }
uint32_t runtime_win_tls_slot(void) { return 0xffffffffu; }  // no guest threads: TlsGetValue gives null
void runtime_rwlock_census(uint64_t* live, uint64_t* found, uint64_t* steps) { *live = *found = *steps = 0; }
void runtime_sema_census(uint64_t* live, uint64_t* found, uint64_t* steps) { *live = *found = *steps = 0; }
void runtime_thread_census(uint64_t* made, uint64_t* finished, uint64_t* found, uint64_t* steps) {
    *made = *finished = *found = *steps = 0;
}
uint64_t runtime_memory_regions() { return 0; }
int (*runtime_dcx_unpacks)(const uint8_t*, size_t, uint32_t);
int (*runtime_file_redirect_drop)(const char*) = nullptr;
int runtime_file_note_damaged(const char*, const char*) { return 0; }
const char* runtime_file_skipped(unsigned) { return nullptr; }
int runtime_file_damaged_certain(void) { return 0; }
}

