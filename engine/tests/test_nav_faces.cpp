// SPDX-License-Identifier: GPL-3.0-or-later
// The navigation face tables that keep an outgrown block for a while (gpu/shim/bbport_nav_faces.cpp, its rules in
// bbport_nav_faces_rules.h).
//   ninja -C out/gpu nav-faces-test && out/gpu/nav-faces-test.exe
//   BB_TEST_EBOOT=path\to\eboot.elf out/gpu/nav-faces-test.exe   also runs the 1.09 game's own marking, growth and face
//                                                                reading, first as they are, then with the hooks
// No game file is in the repo or in CI: without BB_TEST_EBOOT the second part is skipped and says so.
#include "bbport_nav_faces.h"
#include "bbport_nav_faces_rules.h"
#include "engine/engine_hooks.h"
#include "party/coop_hooks.h"
#include "party/eboot_image.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

using namespace BbNavFaces;

static int g_failures = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- What the hooks take from the runtime and the engine ----
static unsigned char* g_image = nullptr;
static std::size_t g_image_size = 0;
constexpr std::size_t kStubs = 1u << 20;
static std::size_t g_stubs_used = 0;
extern "C" void* runtime_low_map(size_t size, int) {
    size = (size + 0xffff) & ~std::size_t{0xffff};
    if (g_stubs_used + size > kStubs) return nullptr;
    void* p = g_image + g_image_size + g_stubs_used;
    g_stubs_used += size;
    return p;
}
#ifdef _WIN32
extern "C" std::uint32_t runtime_win_tls_slot(void) {
    static const DWORD slot = TlsAlloc();
    return slot;
}
#endif
namespace BbEngine {
bool FrameTickInstalled() { return true; }
} // namespace BbEngine

// ---- The rules ----
namespace {
/// The heap: a freed block's first word becomes a link, its memory stays readable for the checks.
struct Heap {
    std::map<u64, std::pair<u32, bool>> blocks; // size, freed
    std::vector<std::vector<u64>> memory;
    int wrong_frees = 0;
    u64 Make(u32 bytes) {
        memory.emplace_back((bytes + 7) / 8);
        const u64 at = reinterpret_cast<u64>(memory.back().data());
        blocks[at] = {bytes, false};
        return at;
    }
    void Free(u64 at, u32 bytes) {
        const auto it = blocks.find(at);
        if (it == blocks.end() || it->second.first != bytes || it->second.second) {
            ++wrong_frees;
            return;
        }
        it->second.second = true;
        const u64 link = 0x7f7f7f7f7f7f7f7full;
        std::memcpy(reinterpret_cast<void*>(at), &link, 8);
    }
    std::size_t Alive() const {
        std::size_t n = 0;
        for (const auto& b : blocks) n += !b.second.second;
        return n;
    }
};

/// The game's growth (+0x419100): `between` runs where another enemy's read can fall, after the free and before the
/// table's pointer is written.
template <typename Between>
void Grow(Heap& heap, Table& t, u32 place_bytes, Between between) {
    const u32 places = t.count ? 2 * u32(t.count) : 1;
    const u64 made = heap.Make(places * place_bytes);
    if (t.data) std::memcpy(reinterpret_cast<void*>(made), reinterpret_cast<void*>(t.data), std::size_t(t.count) * place_bytes);
    if (t.data && !(t.capacity & kNotOwn)) heap.Free(t.data, (t.capacity & kPlaces) * place_bytes);
    between();
    t.data = made;
    t.capacity = places;
}

/// Fills a table to `places` 16-byte places; how many reads through the table's pointer in between were wrong.
int FillTable(Heap& heap, Outgrown* keep, Table& t, int places) {
    int wrong = 0;
    for (int i = 0; i < places; ++i) {
        if (u32(t.count) == (t.capacity & kPlaces)) {
            if (keep) keep->Keep(1, t, 16, 0);
            Grow(heap, t, 16, [&] {
                for (int k = 0; k < t.count; ++k) {
                    wrong += *reinterpret_cast<const u64*>(t.data + u64(k) * 16) != u64(k) + 100;
                }
            });
        }
        *reinterpret_cast<u64*>(t.data + u64(t.count) * 16) = u64(i) + 100;
        ++t.count;
    }
    return wrong;
}

void TestRules() {
    std::vector<Block> due;
    {
        Heap heap;
        Table t{0, 0, kNotOwn};
        CHECK(FillTable(heap, nullptr, t, 100) > 0); // the game's own: a reader meets the freed block
    }
    Heap heap;
    Outgrown keep;
    Table t{0, 0, kNotOwn}; // as the game makes an empty one
    CHECK(FillTable(heap, &keep, t, 100) == 0);
    CHECK(!(t.capacity & kNotOwn)); // the new block is the table's own again
    CHECK(heap.Alive() == 8);       // 1, 2, 4, ... 128 places: nothing freed yet
    // Not before both the frames and the time are over.
    for (u64 frame = 0; frame < Outgrown::kFrames; ++frame) {
        keep.Tick(100000, due);
        CHECK(due.empty());
    }
    Table late{heap.Make(32), 2, 2};
    CHECK(keep.Keep(1, late, 16, 100000));
    keep.Tick(Outgrown::kMs - 1, due);
    CHECK(due.empty());
    keep.Tick(100000, due);
    CHECK(due.size() == 7);
    for (const Block& b : due) heap.Free(b.data, b.bytes); // with the sizes they were made with, each once
    CHECK(heap.wrong_frees == 0);
    CHECK(heap.Alive() == 2); // the table's and the late one
    // A second load soon after: the late block still has its own frames to wait.
    for (u64 frame = 0; frame + 2 < Outgrown::kFrames; ++frame) {
        keep.Tick(200000, due);
        CHECK(due.empty());
    }
    keep.Tick(200000, due);
    CHECK(due.size() == 1 && due[0].data == late.data && due[0].bytes == 32 && due[0].allocator == 1);
    keep.Tick(300000, due);
    CHECK(due.empty());
    // Nothing of the table's own to keep.
    Table none{0, 0, 0}, foreign{0x1000, 2, 2 | kNotOwn};
    CHECK(!keep.Keep(1, none, 16, 0) && none.capacity == 0);
    CHECK(!keep.Keep(1, foreign, 16, 0) && foreign.capacity == (2 | kNotOwn));
    // Bounded while no frames come; a table over the limit is left as the game has it.
    Outgrown full;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < Outgrown::kMostBlocks + 10; ++i) {
        Table one{0x1000, 1, 1};
        const bool ok = full.Keep(1, one, 16, 0);
        kept += ok;
        CHECK(ok == !!(one.capacity & kNotOwn));
    }
    CHECK(kept == Outgrown::kMostBlocks);
    Outgrown big;
    Table half{0x1000, 1, Outgrown::kMostBytes / 32}, more = half, third = half;
    CHECK(big.Keep(1, half, 16, 0) && big.Keep(1, more, 16, 0) && !big.Keep(1, third, 16, 0));
}

// ---- The game's own code ----
constexpr u64 kMark = 0x1dca7d0, kCentre = 0x25ae440, kAllocator = 0x54018b0, kMemcpy = 0x2bbe578, kCheckValue = 0x53e3be0,
              kRouterSlot = 0x53e40f8;
using MarkFn = u32*(BB_COOP_SYSV*)(void* faces, int count, Table* own, void* made, void* data, Table* own_data, Table* places,
                                   int face, int data_words);
using CentreFn = void(BB_COOP_SYSV*)(const void* instance, int face, float* out);
constexpr int kFaces = 64;

struct Instance {
    alignas(16) unsigned char bytes[0x200];
    std::vector<unsigned char> faces, edges, vertices;
    std::vector<s32> data, places, edge_places;
    float centre[kFaces];
    template <typename T> T& At(u64 off) { return *reinterpret_cast<T*>(bytes + off); }
    Instance() : faces(kFaces * 16), edges(kFaces * 3 * 20), vertices(kFaces * 3 * 16 + 16), data(kFaces), places(kFaces, -1),
                 edge_places(kFaces * 3, -1) {
        std::memset(bytes, 0, sizeof(bytes));
        for (int f = 0; f < kFaces; ++f) {
            const s32 first = f * 3;
            const std::int16_t count = 3;
            std::memcpy(&faces[f * 16], &first, 4);
            std::memcpy(&faces[f * 16 + 8], &count, 2);
            for (int e = 0; e < 3; ++e) {
                const s32 v = first + e;
                std::memcpy(&edges[(first + e) * 20], &v, 4);
                const float x = float(f + 1);
                std::memcpy(&Aligned()[(first + e) * 16], &x, 4);
            }
        }
        At<void*>(0x10) = faces.data();
        At<s32>(0x18) = kFaces;
        At<void*>(0x20) = edges.data();
        At<s32>(0x28) = kFaces * 3;
        At<void*>(0x30) = Aligned();
        At<s32>(0x38) = kFaces * 3;
        At<void*>(0x40) = data.data();
        At<s32>(0x48) = 1;
        At<float>(0x70) = At<float>(0x84) = At<float>(0x98) = 1.0f;
        At<Table>(0xd0) = {reinterpret_cast<u64>(edge_places.data()), kFaces * 3, u32(kFaces * 3) | kNotOwn};
        At<Table>(0xe0) = {reinterpret_cast<u64>(places.data()), kFaces, kFaces | kNotOwn};
        At<Table>(0xf0) = {0, 0, kNotOwn};
        At<Table>(0x160) = {0, 0, kNotOwn};
    }
    unsigned char* Aligned() { return reinterpret_cast<unsigned char*>((reinterpret_cast<u64>(vertices.data()) + 15) & ~u64{15}); }
    void Mark(int face) {
        u32* word = reinterpret_cast<MarkFn>(g_image + kMark)(faces.data(), kFaces, &At<Table>(0xf0), bytes + 0x180, data.data(),
                                                              &At<Table>(0x160), &At<Table>(0xe0), face, 1);
        *word = u32(face) + 1;
    }
    bool CentreRight(int face) const {
        alignas(16) float out[4] = {};
        reinterpret_cast<CentreFn>(g_image + kCentre)(bytes, face, out);
        return out[0] > float(face) + 0.99f && out[0] < float(face) + 1.01f;
    }
};

struct GameHeap {
    std::atomic<int> made{0}, freed{0}, frees_in_growth{0}, wrong{0}, wrong_size{0};
    std::map<u64, u32> alive;
    Instance* growing = nullptr;
    int marked[kFaces] = {}, marks = 0;
} g_heap;

/// Another enemy asks for the marked faces' centres here.
void ReadBeside() {
    if (!g_heap.growing) return;
    for (int i = 0; i < g_heap.marks; ++i) g_heap.wrong += !g_heap.growing->CentreRight(g_heap.marked[i]);
}
BB_COOP_SYSV u64 HeapMake(u64, s32* bytes) {
    void* p = std::calloc(1, std::size_t(*bytes) + 16);
    ++g_heap.made;
    g_heap.alive[reinterpret_cast<u64>(p)] = u32(*bytes);
    ReadBeside();
    return reinterpret_cast<u64>(p);
}
BB_COOP_SYSV void HeapFree(u64, u64 block, s32 bytes) { // the memory is never given back: a late read shows, it does not crash
    const auto it = g_heap.alive.find(block);
    if (it == g_heap.alive.end() || it->second != u32(bytes)) ++g_heap.wrong_size;
    else g_heap.alive.erase(it);
    ++g_heap.freed;
    if (g_heap.growing) ++g_heap.frees_in_growth;
    // As the next owner would leave a face: another first edge.
    const s32 other = 0;
    for (s32 at = 0; at + 4 <= bytes; at += 16) std::memcpy(reinterpret_cast<void*>(block + u64(at)), &other, 4);
    ReadBeside();
}
BB_COOP_SYSV u64 HeapResize(u64 self, u64 block, s32 old_bytes, s32* bytes) {
    const u64 made = HeapMake(self, bytes);
    if (block) {
        std::memcpy(reinterpret_cast<void*>(made), reinterpret_cast<void*>(block), std::size_t(old_bytes));
        HeapFree(self, block, old_bytes);
    }
    return made;
}
BB_COOP_SYSV void* GameMemcpy(void* to, const void* from, u64 n) { return std::memcpy(to, from, n); }

/// Marks all faces of `instances` meshes, every read beside a growth checked.
void MarkMeshes(int instances, std::vector<Instance*>& all) {
    for (int k = 0; k < instances; ++k) {
        Instance* it = new Instance;
        all.push_back(it);
        g_heap.marks = 0;
        for (int i = 0; i < kFaces; ++i) {
            const int face = (i * 37 + k * 11) % kFaces;
            g_heap.growing = it;
            it->Mark(face);
            g_heap.growing = nullptr;
            g_heap.marked[g_heap.marks++] = face;
        }
        const Table faces = it->At<Table>(0xf0), data = it->At<Table>(0x160);
        CHECK(faces.count == kFaces && data.count == kFaces && !(faces.capacity & kNotOwn) && !(data.capacity & kNotOwn));
        for (int f = 0; f < kFaces; ++f) {
            CHECK(it->CentreRight(f));
            CHECK(reinterpret_cast<const u32*>(data.data)[it->places[std::size_t(f)]] == u32(f) + 1);
        }
    }
}

/// Real threads reading while this one marks; how many reads were wrong.
u64 ReadersBeside(int instances) {
    std::atomic<Instance*> current{nullptr};
    std::atomic<bool> stop{false};
    std::atomic<u64> wrong{0}, reads{0};
    std::vector<std::thread> readers;
    for (int r = 0; r < 3; ++r) {
        readers.emplace_back([&, r] {
            for (u64 n = u64(r); !stop.load(std::memory_order_relaxed); n += 7) {
                Instance* it = current.load(std::memory_order_acquire);
                if (!it) continue;
                wrong += !it->CentreRight(int(n % kFaces));
                ++reads;
            }
        });
    }
    std::vector<Instance*> all;
    for (int k = 0; k < instances; ++k) {
        Instance* it = new Instance;
        all.push_back(it);
        current.store(it, std::memory_order_release);
        for (int i = 0; i < kFaces; ++i) it->Mark((i * 37) % kFaces);
    }
    stop = true;
    for (std::thread& t : readers) t.join();
    std::printf("  %d meshes marked beside three readers: %llu of %llu reads wrong\n", instances,
                static_cast<unsigned long long>(wrong.load()), static_cast<unsigned long long>(reads.load()));
    return wrong;
}

void TestGame(const char* path) {
    std::vector<unsigned char> file;
    if (!bbparty::eboot_image_stream(path, [&](const void* d, std::size_t n) {
            const auto* p = static_cast<const unsigned char*>(d);
            file.insert(file.end(), p, p + n);
        }) || file.size() < 0x54018b8) {
        CHECK(!"BB_TEST_EBOOT is not the game's executable");
        return;
    }
    g_image_size = (file.size() + 0xffff) & ~std::size_t{0xffff};
#ifdef _WIN32
    g_image = static_cast<unsigned char*>(VirtualAlloc(nullptr, g_image_size + kStubs, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
#else
    g_image = static_cast<unsigned char*>(mmap(nullptr, g_image_size + kStubs, PROT_READ | PROT_WRITE | PROT_EXEC,
                                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
#endif
    std::memcpy(g_image, file.data(), file.size());
    static u64 check_value = 0x1234;
    static u64 methods[8] = {};
    methods[0x20 / 8] = reinterpret_cast<u64>(&HeapMake);
    methods[0x28 / 8] = reinterpret_cast<u64>(&HeapFree);
    methods[0x30 / 8] = reinterpret_cast<u64>(&HeapResize);
    *reinterpret_cast<u64*>(g_image + kCheckValue) = reinterpret_cast<u64>(&check_value);
    *reinterpret_cast<u64*>(g_image + kAllocator) = reinterpret_cast<u64>(methods);
    const unsigned char jump[6] = {0xff, 0x25, 0, 0, 0, 0};
    std::memcpy(g_image + kMemcpy, jump, 6);
    const u64 copy = reinterpret_cast<u64>(&GameMemcpy);
    std::memcpy(g_image + kMemcpy + 6, &copy, 8);
#ifdef _WIN32
    static u64 thread_block[2] = {};
    *reinterpret_cast<u64*>(g_image + kRouterSlot) = 8;
    TlsSetValue(runtime_win_tls_slot(), thread_block);
#endif

    std::vector<Instance*> all;
    MarkMeshes(100, all);
    std::printf("  the game's own growth: %d reads wrong, %d blocks freed inside a growth\n", g_heap.wrong.load(),
                g_heap.frees_in_growth.load());
    CHECK(g_heap.wrong > 0 && g_heap.frees_in_growth > 0); // the fault
    ReadersBeside(300);

    CHECK(coop::HooksInit(g_image, g_image_size));
    Install();
    g_heap.wrong = g_heap.frees_in_growth = 0;
    const int freed = g_heap.freed;
    const std::size_t alive = g_heap.alive.size();
    MarkMeshes(100, all);
    std::printf("  with the hooks: %d reads wrong, %d blocks freed inside a growth\n", g_heap.wrong.load(),
                g_heap.frees_in_growth.load());
    CHECK(g_heap.wrong == 0 && g_heap.frees_in_growth == 0 && g_heap.freed == freed);
    CHECK(ReadersBeside(200) == 0); // with the meshes above 3600 blocks, below the limit
    CHECK(g_heap.freed == freed);
    // The old blocks go once their frames and time are over, each once, with the size it was made with.
    std::this_thread::sleep_for(std::chrono::milliseconds(Outgrown::kMs + 50));
    for (u64 frame = 0; frame <= Outgrown::kFrames; ++frame) {
        CHECK(g_heap.freed == freed);
        Tick();
    }
#ifdef _WIN32
    CHECK(g_heap.freed == freed); // this thread has no memory router: they wait
    thread_block[1] = 1;
    for (u64 frame = 0; frame <= Outgrown::kFrames; ++frame) Tick();
#endif
    CHECK(g_heap.freed == freed + 300 * 2 * 6); // 1, 2, 4, ... 64 places: six blocks outgrown in each of two tables
    CHECK(g_heap.alive.size() == alive + 300 * 2);
    CHECK(g_heap.wrong_size == 0);
    for (Instance* it : all) CHECK(it->CentreRight(5));
}
} // namespace

int main() {
    TestRules();
    const char* eboot = std::getenv("BB_TEST_EBOOT");
    if (eboot && eboot[0]) TestGame(eboot);
    else std::printf("  the game's own code: skipped (BB_TEST_EBOOT not set)\n");
    std::printf("nav-faces-test: %d checks, %s\n", g_checks, g_failures ? "FAILED" : "OK");
    std::fflush(stdout);
    return g_failures ? 1 : 0;
}
