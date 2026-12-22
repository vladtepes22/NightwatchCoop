// SPDX-License-Identifier: GPL-3.0-or-later
// The block pool guard's rules (gpu/shim/bbport_pool_guard_rules.h) on hand-made pools.
// ninja -C out/gpu pool-guard-test
#include "bbport_pool_guard_rules.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <deque>
#include <set>
#include <thread>

using namespace BbPoolGuard;

namespace {
u64 At(const void* p) { return reinterpret_cast<u64>(p); }
Node* N(u64 a) { return reinterpret_cast<Node*>(a); }

struct Pool {
    alignas(16) u8 bytes[0x100]{};
    std::deque<Node> store;

    u64 Sentinel() { return At(bytes) + kSentinel; }
    u64 List(int i) { return At(bytes) + kLists[i]; }
    u64 Head(int i) { return Load(List(i)); }
    Pool() { N(Sentinel())->link = N(Sentinel())->free_before = Sentinel(); }

    u64 Make(u64 state) {
        store.push_back(Node{state, 0x10000 * store.size(), 0, 0, 0, 0});
        return At(&store.back());
    }
    u64 Free() { // into the ring, behind the sentinel
        const u64 n = Make(0), s = Sentinel();
        N(n)->link = N(s)->link;
        N(n)->free_before = s;
        N(N(s)->link)->free_before = n;
        N(s)->link = n;
        return n;
    }
    static void Push(u64 list, u64 node) { // as a release does
        u64 head = Load(list);
        do {
            __atomic_store_n(&N(node)->link, head, __ATOMIC_RELEASE);
        } while (!__atomic_compare_exchange_n(reinterpret_cast<u64*>(list), &head, node, false, __ATOMIC_ACQ_REL,
                                              __ATOMIC_ACQUIRE));
    }
    int Check() { // as the hook does, all four
        int broken = 0;
        for (int i = 0; i < 4; ++i) {
            const Followed f = CheckList(List(i), Sentinel(), [&](u64, const Followed&) { ++broken; });
            assert(!f.cycle);
        }
        return broken;
    }
    std::vector<u64> Blocks(int i, std::size_t most = 1 << 20) {
        std::vector<u64> v;
        for (u64 at = Head(i); at; at = LinkOf(at)) {
            v.push_back(at);
            assert(v.size() <= most); // it ends
        }
        return v;
    }
};

void TestHealthy() {
    for (const int length : {0, 1, 2, 3, 4, 5, 7, 8, 9, 64, 1000}) {
        Pool p;
        for (int i = 0; i < 5; ++i) p.Free();
        for (int l = 0; l < 4; ++l) {
            for (int i = 0; i < length; ++i) Pool::Push(p.List(l), p.Make(l < 2 ? 0x1001 : i % 2 ? 4 : 2));
        }
        const std::deque<Node> before = p.store;
        u8 pool_before[sizeof(p.bytes)];
        std::memcpy(pool_before, p.bytes, sizeof(p.bytes));
        assert(p.Check() == 0);
        assert(std::memcmp(pool_before, p.bytes, sizeof(p.bytes)) == 0);
        for (std::size_t i = 0; i < before.size(); ++i) assert(std::memcmp(&before[i], &p.store[i], sizeof(Node)) == 0);
        const Followed f = Follow(p.Head(2), p.Sentinel());
        assert(!f.cycle && f.steps == u64(length) && f.reads_free == 0);
    }
}

void TestSelfLoop() {
    Pool p;
    const u64 good = p.Make(4), twice = p.Make(2);
    Pool::Push(p.List(3), good);
    Pool::Push(p.List(2), twice);
    Pool::Push(p.List(2), twice); // released twice
    assert(LinkOf(twice) == twice);
    const Followed f = Follow(p.Head(2), p.Sentinel());
    assert(f.cycle && !f.free_ring);
    const Shape s = ShapeOf(p.Head(2), 8);
    assert(s.lead == 0 && s.cycle == 1 && s.nodes.size() == 1 && s.nodes[0] == twice);
    assert(p.Check() == 1);
    assert(p.Head(2) == 0 && p.Head(3) == good && LinkOf(good) == 0); // the other list keeps its block
    assert(LinkOf(twice) == twice);                                   // set aside, not touched
    assert(p.Check() == 0);                                           // and said once
}

void TestIntoFreeRing() {
    for (const int lead : {1, 2, 3, 6, 40}) {
        for (const int free : {1, 2, 9, 100}) {
            Pool p;
            std::vector<u64> ring;
            for (int i = 0; i < free; ++i) ring.push_back(p.Free());
            const u64 entry = ring[free / 2];
            const u64 ring_next = LinkOf(entry);
            u64 last = p.Make(2);
            const u64 first = last;
            Pool::Push(p.List(0), last);
            N(first)->link = entry; // the block behind it was taken for free and handed to the ring
            for (int i = 1; i < lead; ++i) Pool::Push(p.List(0), p.Make(2));
            const u64 head = p.Head(0);
            const Followed f = Follow(head, p.Sentinel());
            assert(f.cycle && f.free_ring);
            const Shape s = ShapeOf(head, 4096);
            assert(s.lead == u64(lead) && s.cycle == u64(free) + 1);
            assert(s.nodes.size() == std::size_t(lead + free + 1) && s.nodes[lead] == entry);
            assert(std::set<u64>(s.nodes.begin(), s.nodes.end()).size() == s.nodes.size());
            assert(ShapeOf(head, 3).nodes.size() == std::min<std::size_t>(3, lead + free + 1));
            assert(p.Check() == 1 && p.Head(0) == 0);
            // The free ring is whole.
            assert(LinkOf(entry) == ring_next);
            int around = 0;
            for (u64 at = LinkOf(p.Sentinel()); at != p.Sentinel(); at = LinkOf(at)) ++around;
            assert(around == free);
        }
    }
}

void TestReadsFree() {
    Pool p;
    const u64 odd_one = p.Make(0);
    Pool::Push(p.List(2), odd_one);
    Pool::Push(p.List(2), p.Make(2));
    const Followed f = Follow(p.Head(2), p.Sentinel());
    assert(!f.cycle && f.reads_free == odd_one);
    assert(p.Check() == 0 && p.Blocks(2).size() == 2); // said, not taken
}

void TestReleasedMeanwhile() {
    // Blocks released between the check and the set-aside stay on the list.
    Pool p;
    const u64 bad = p.Make(2);
    Pool::Push(p.List(1), bad);
    Pool::Push(p.List(1), bad);
    const u64 a = p.Make(2), b = p.Make(4);
    int reports = 0;
    CheckList(p.List(1), p.Sentinel(), [&](u64 head, const Followed&) {
        assert(head == bad);
        ++reports;
        Pool::Push(p.List(1), a);
        Pool::Push(p.List(1), b);
    });
    assert(reports == 1 && p.Blocks(1) == (std::vector<u64>{b, a}));

    // One of them released twice as well: the check comes round again.
    Pool q;
    const u64 c = q.Make(2), d = q.Make(2);
    Pool::Push(q.List(1), c);
    Pool::Push(q.List(1), c);
    reports = 0;
    CheckList(q.List(1), q.Sentinel(), [&](u64, const Followed&) {
        if (++reports == 1) {
            Pool::Push(q.List(1), d);
            Pool::Push(q.List(1), d);
        }
    });
    assert(reports == 2 && q.Head(1) == 0);

    // Broken again at every try: the list still ends.
    Pool r;
    const u64 e = r.Make(2);
    Pool::Push(r.List(1), e);
    Pool::Push(r.List(1), e);
    CheckList(r.List(1), r.Sentinel(), [&](u64, const Followed&) {
        const u64 n = r.Make(2);
        Pool::Push(r.List(1), n);
        Pool::Push(r.List(1), n);
    });
    assert(r.Blocks(1).empty());
}

void TestThreads() {
    // Two threads release while the check runs, one broken block among them: every other block is kept.
    constexpr int kEach = 20000;
    Pool p;
    std::vector<u64> mine[2];
    for (auto& v : mine) {
        for (int i = 0; i < kEach; ++i) v.push_back(p.Make(2));
    }
    const u64 bad = p.Make(2);
    Pool::Push(p.List(0), bad);
    Pool::Push(p.List(0), bad);
    std::atomic<int> running{2};
    std::thread threads[2];
    for (int t = 0; t < 2; ++t) {
        threads[t] = std::thread([&, t] {
            for (const u64 n : mine[t]) Pool::Push(p.List(0), n);
            --running;
        });
    }
    int broken = 0;
    u64 lost = 0; // put in front of the broken one before it was found
    const auto check = [&] {
        CheckList(p.List(0), p.Sentinel(), [&](u64 head, const Followed&) {
            ++broken;
            lost += ShapeOf(head, 0).lead;
        });
    };
    while (running) check();
    for (auto& t : threads) t.join();
    check();
    assert(broken == 1);
    const std::vector<u64> left = p.Blocks(0);
    assert(std::set<u64>(left.begin(), left.end()).size() == left.size());
    assert(std::set<u64>(left.begin(), left.end()).count(bad) == 0);
    assert(left.size() + lost == 2 * kEach); // and not one more
}

u64 CallTarget(u64 at, const u8* call) {
    std::int32_t rel;
    std::memcpy(&rel, call + 1, sizeof(rel));
    return at + 5 + u64(std::int64_t(rel));
}

void TestReleaseOrder() {
    for (const ReleaseSite& site : kReleases) {
        u8 out[sizeof(site.code)]{};
        assert(StoreBeforePush(site.code, site.size, out));
        const std::size_t store = site.size - kPushSize;
        assert(store == 7 || store == 10);
        assert(CallTarget(site.offset + kPushCall, site.code + kPushCall) == kPushFunction);
        assert(std::memcmp(out, site.code + kPushSize, store) == 0);
        assert(out[store + kPushCall] == 0xe8);
        assert(CallTarget(site.offset + store + kPushCall, out + store + kPushCall) == kPushFunction);
        // The rest of the loop as it was.
        assert(std::memcmp(out + store, site.code, kPushCall + 1) == 0);
        assert(std::memcmp(out + store + kPushCall + 5, site.code + kPushCall + 5, kPushSize - kPushCall - 5) == 0);
    }
    u8 other[34], out[34];
    std::memcpy(other, kReleases[0].code, sizeof(other));
    other[kPushCall] = 0x90;
    assert(!StoreBeforePush(other, sizeof(other), out));
    assert(!StoreBeforePush(kReleases[0].code, kPushSize, out));
}
} // namespace

int main() {
    TestHealthy();
    TestSelfLoop();
    TestIntoFreeRing();
    TestReadsFree();
    TestReleasedMeanwhile();
    TestThreads();
    TestReleaseOrder();
    std::puts("pool-guard-test: ok");
}
