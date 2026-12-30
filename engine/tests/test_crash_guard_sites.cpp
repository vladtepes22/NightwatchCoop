// SPDX-License-Identifier: GPL-3.0-or-later
// The crash guards' code patches (gpu/shim/bbport_crash_guards.cpp), installed by PatchImage into an image that holds only
// the instructions they check, and run. What the game does around those instructions is stood in for by small routines
// here, so no game file is needed.
//   ninja -C out/gpu crash-guard-sites-test && out/gpu/crash-guard-sites-test.exe
#include "bbport_crash_guards.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#define SYSV __attribute__((sysv_abi))

namespace {
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

constexpr std::size_t kImageSize = 0x5400000, kStubs = 0x10000;
u8* g_image = nullptr;

u8* NewImage() {
#ifdef _WIN32
    void* p = VirtualAlloc(nullptr, kImageSize + kStubs, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#else
    void* p = mmap(nullptr, kImageSize + kStubs, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) p = nullptr;
#endif
    if (!p) {
        std::fprintf(stderr, "no memory for the test image\n");
        std::exit(2);
    }
    return static_cast<u8*>(p);
}
void Put(u64 off, std::initializer_list<u8> bytes) { std::memcpy(g_image + off, bytes.begin(), bytes.size()); }
/// jmp [rip]; dq target
void PutJump(u64 off, void (*target)()) {
    Put(off, {0xff, 0x25, 0, 0, 0, 0});
    std::memcpy(g_image + off + 6, &target, 8);
}
} // namespace

// ---- What the guards take from the runtime ----
extern "C" void* runtime_low_map(size_t, int) { return g_image + kImageSize; }
extern "C" int runtime_memory_is_mapped(std::uintptr_t address, std::uint64_t) { return address >= 0x10000; }
extern "C" int runtime_guest_mutex_acquire(void**, std::uint64_t, std::uint64_t* waited) {
    if (waited) *waited = 0;
    return 3;
}
extern "C" void runtime_guest_mutex_release(void**) {}

// ---- The UI batch loop with converted meshes (+0x11dee0): the game's instructions from +0x11df30 to +0x11df79 are in the
// image; TestFill and TestNext below stand for the rest of the loop, with the registers and frame slots it uses. ----
struct Mesh {        // one element of the batch, as far as the loop reads it
    u8 pad[0x44];
    u32 vertices, indices;
};
static_assert(offsetof(Mesh, vertices) == 0x44 && offsetof(Mesh, indices) == 0x48);

extern "C" {
u64 test_map_vertices, test_map_indices; // what the renderer's map gives
u64 test_maps;                           // how often it was asked
u64 test_end_vertices, test_end_first;   // the loop's running offsets at its end
void SYSV TestMap(void*, void*, u64* vertices, u64* indices) {
    ++test_maps;
    *vertices = test_map_vertices;
    *indices = test_map_indices;
}
struct Filled { u64 to; const Mesh* mesh; };
static std::vector<Filled> g_filled;
void SYSV TestFilled(u64 to, const Mesh* mesh) { g_filled.push_back({to, mesh}); }

void SYSV TestLoop(void* head, void* renderer, Mesh* const* meshes, u64 count);
void TestFill();
void TestNext();
u64 SYSV TestAdd(void* site, u64 base, u64 offset);
void TestAddNext();
void TestAddEnd();
}

__asm__(
    ".text\n"
    ".globl TestLoop\n"
    "TestLoop:\n"
    "  pushq %rbp\n  movq %rsp, %rbp\n  pushq %rbx\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
    "  subq $0x228, %rsp\n"
    "  movq %rdi, -0x240(%rbp)\n  movq %rsi, -0x200(%rbp)\n  movq %rdx, -0x238(%rbp)\n  movq %rcx, -0x230(%rbp)\n"
    "  movq $0, -0x1c8(%rbp)\n  movq $0, -0x1d0(%rbp)\n"
    "  xorl %r8d, %r8d\n  xorl %r12d, %r12d\n  xorl %r13d, %r13d\n  xorl %r14d, %r14d\n"
    "  movq (%rdx), %r15\n"
    "  jmpq *%rdi\n"
    // +0x11df79: the converting copy to rcx + r8, then the loop's bookkeeping as at +0x11dfcf
    ".globl TestFill\n"
    "TestFill:\n"
    "  leaq (%rcx,%r8), %rdi\n  movq %r15, %rsi\n  callq TestFilled\n"
    "  movl -0x1ec(%rbp), %r12d\n  leaq 0x44(%r15), %rax\n  addq $0x48, %r15\n"
    // +0x11dffc: rax the vertex count's place, r15 the index count's; 16 bytes a vertex
    ".globl TestNext\n"
    "TestNext:\n"
    "  movl (%rax), %eax\n  movl %eax, %ecx\n  shll $4, %ecx\n"
    "  movq -0x1e0(%rbp), %rsi\n  addq %rcx, %rsi\n"
    "  movl (%r15), %ecx\n  leaq (%r13,%rcx,2), %r13\n  addl %eax, %r12d\n  incl %r14d\n"
    "  movq %rsi, %r8\n"
    "  cmpq -0x230(%rbp), %r14\n  jae 1f\n"
    "  movq -0x238(%rbp), %rdx\n  movq (%rdx,%r14,8), %r15\n"
    "  jmpq *-0x240(%rbp)\n"
    "1:\n"
    "  movq %r8, test_end_vertices(%rip)\n  movl %r12d, %eax\n  movq %rax, test_end_first(%rip)\n"
    "  addq $0x228, %rsp\n  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbx\n  popq %rbp\n  retq\n"
    // The mesh fill's place (+0x10b3406): r13 the mesh's offset, [rbp-0x50] the mapped pointer. 0: skipped, else what
    // it would fill.
    ".globl TestAdd\n"
    "TestAdd:\n"
    "  pushq %rbp\n  movq %rsp, %rbp\n  pushq %rbx\n  pushq %r12\n  pushq %r13\n  subq $0x58, %rsp\n"
    "  movq %rsi, -0x50(%rbp)\n  movq %rdx, %r13\n"
    "  jmpq *%rdi\n"
    ".globl TestAddNext\n"
    "TestAddNext:\n"
    "  movq -0x50(%rbp), %rax\n  cmpq %r13, %rax\n  je 2f\n  movq $-1, %rax\n  jmp 2f\n"
    ".globl TestAddEnd\n"
    "TestAddEnd:\n"
    "  xorl %eax, %eax\n"
    "2:\n"
    "  addq $0x58, %rsp\n  popq %r13\n  popq %r12\n  popq %rbx\n  popq %rbp\n  retq\n");

namespace {
constexpr u64 kBatchLoop = 0x11df30;

void PutMeshCode() {
    Put(0x11df1d, {0x49, 0x8d, 0x47, 0x44, 0x49, 0x83, 0xc7, 0x48, 0xe9, 0xd2, 0x00, 0x00, 0x00});
    // The loop's converting branch up to the copy's set-up: the pointer of the batch's first map is kept, the later
    // meshes jump over the map call.
    Put(kBatchLoop, {0x44, 0x89, 0xa5, 0x14, 0xfe, 0xff, 0xff, 0x48, 0x8b, 0x8d, 0x38, 0xfe, 0xff, 0xff, 0x48, 0x85, 0xc9,
                     0x75, 0x2f, 0x48, 0x8b, 0xbd, 0x00, 0xfe, 0xff, 0xff, 0x48, 0x8b, 0x07, 0x48, 0x8b, 0xb5, 0x40, 0xfe,
                     0xff, 0xff, 0x48, 0x8d, 0x95, 0x38, 0xfe, 0xff, 0xff, 0x48, 0x8d, 0x8d, 0x30, 0xfe, 0xff, 0xff, 0x4d,
                     0x89, 0xc4, 0xff, 0x50, 0x78, 0x4d, 0x89, 0xe0, 0x48, 0x8b, 0x8d, 0x38, 0xfe, 0xff, 0xff, 0x4c, 0x89,
                     0x85, 0x20, 0xfe, 0xff, 0xff, 0x44, 0x88, 0xb5, 0x2f, 0xfe, 0xff, 0xff});
    PutJump(0x11df80, &TestFill);
    PutJump(0x11dffc, &TestNext);
    Put(0x10b3406, {0x4c, 0x03, 0x6d, 0xb0, 0x4c, 0x89, 0x6d, 0xb0}); // add r13, [rbp-0x50]; mov [rbp-0x50], r13
    PutJump(0x10b340e, &TestAddNext);
    Put(0x10b349f, {0x48, 0x8b, 0x05, 0, 0, 0, 0}); // the epilogue's first load
    PutJump(0x10b34a6, &TestAddEnd);
}

/// The batch `sizes` (vertices each, three indices a mesh) with the map giving `vertices`.
void RunBatch(u64 vertices, const std::vector<u32>& sizes) {
    static std::vector<Mesh> meshes;
    meshes.assign(sizes.size(), Mesh{});
    std::vector<Mesh*> batch;
    u32 total = 0;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        meshes[i].vertices = sizes[i];
        meshes[i].indices = 3;
        batch.push_back(&meshes[i]);
        total += sizes[i];
    }
    void* methods[0x80 / 8] = {};
    methods[0x78 / 8] = reinterpret_cast<void*>(&TestMap);
    void* renderer = methods;
    test_map_vertices = vertices;
    test_map_indices = vertices + 0x4000;
    test_maps = 0;
    g_filled.clear();
    TestLoop(g_image + kBatchLoop, &renderer, batch.data(), batch.size());
    // Skipped or filled, the loop's running offsets come out the same.
    CHECK(test_end_vertices == u64{total} * 16);
    CHECK(test_end_first == total);
}

void TestBatch() {
    // A buffer with memory: mapped once, every mesh filled at its place.
    const u64 good = 0x1000000000;
    RunBatch(good, {10, 20, 30});
    CHECK(test_maps == 1);
    CHECK(g_filled.size() == 3);
    if (g_filled.size() == 3) {
        CHECK(g_filled[0].to == good);
        CHECK(g_filled[1].to == good + 10 * 16);
        CHECK(g_filled[2].to == good + 30 * 16);
    }
    // One without: the chunk's base is null, the mesh's place in it 0x6250 (NW-4838380). The second mesh of the batch
    // does not map again; it jumped past a check that sat behind the map call.
    RunBatch(0x6250, {0x3a, 20, 30});
    CHECK(test_maps == 1);
    CHECK(g_filled.empty());
    // Deeper in such a chunk (0xc0000 bytes).
    RunBatch(0x10000, {10, 20});
    CHECK(g_filled.empty());
    RunBatch(0xbfff0, {10, 20});
    CHECK(g_filled.empty());
    // Its first place: a null pointer, mapped anew for each mesh.
    RunBatch(0, {10, 20, 30});
    CHECK(test_maps == 3);
    CHECK(g_filled.empty());
    // The guest's lowest address counts as memory.
    RunBatch(0x800000000, {10, 20});
    CHECK(g_filled.size() == 2);
}

void TestMeshAdd() {
    void* site = g_image + 0x10b3406;
    CHECK(TestAdd(site, 0x1000000000, 0x40) == 0x1000000040);
    CHECK(TestAdd(site, 0x800000000, 0) == 0x800000000);
    CHECK(TestAdd(site, 0, 0) == 0);
    CHECK(TestAdd(site, 0x6250, 0x3a0) == 0);
    CHECK(TestAdd(site, 0x10000, 0x40) == 0);
    CHECK(TestAdd(site, 0xbfff0, 0x40) == 0);
}
} // namespace

int main() {
    g_image = NewImage();
    PutMeshCode();
    BbCrashGuards::PatchImage(g_image, kImageSize);
    TestBatch();
    TestMeshAdd();
    std::printf("crash-guard-sites-test: %d checks, %s\n", g_checks, g_failures ? "FAILED" : "OK");
    std::fflush(stdout);
    return g_failures ? 1 : 0;
}
