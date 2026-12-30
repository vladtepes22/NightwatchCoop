// A packed game file whose data turns out damaged while its chunks still come (gpu/shim/bbport_damaged_stream.h, clinic
// NW-9c4f91d), played on a small model of the game's loader: the file loader (one chunk at a time, buffers from a pool of 232),
// one post-processor with three units, and the tasks. The model's rules are the game's: a push sets the task's unpack state
// to "queued", a chunk without a unit is dropped, a stream closed without a unit stops the game, a finished task closes its
// file, and a read of a closed file fails. ninja -C out/gpu damaged-stream-test
#include "bbport_damaged_stream.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <vector>

using namespace bbport::damaged;

namespace {
constexpr std::uint64_t kChunk = 64 * 1024;
constexpr int kPool = 232, kQueued = 6, kWorking = 0xa, kDone = 0xb, kFirst = 3;
constexpr int kNoResult = 0xe, kFailed = 0x11, kCancelled = 0x12;

struct File {
    std::uint64_t bytes = 0;          // on the disk
    std::uint64_t bad_at = ~0ull;     // the chunk with this offset does not unpack
    Plan plan = Plan::kNone;          // what the hook decides about it
    bool original_bad = false;        // Plan::kOriginal: the original does not unpack either: `then`
    Plan then = Plan::kLeaveOut;
    std::uint64_t read_fails_at = ~0ull;
    std::uint64_t claims = 0;         // its header's length, when it is not the true one
    bool ends_early = false;          // no bad step, but the data is not all of the file
};
struct Task {
    File f;
    Stream stream;
    std::uint64_t read = 0;
    int state = kFirst, result = kNoResult;
    bool unit = false, closed = false, finished = false, reading = true, close_sent = false;
    int originals = 0;                // times the original was written into the buffer
    bool left_out = false, whole = false;
};
struct Item {
    int task;
    std::uint64_t bytes;              // 0: close the stream
    bool first, bad;
};
enum class End { kFinished, kWaits, kGameStops };

struct Model {
    std::vector<Task> tasks;
    std::deque<Item> queue;
    int free = kPool, pushes = 0;
    bool at_once = false;             // beta 1 as it was: the answer at the damaged chunk, not at the last one
    bool stopped = false;

    void Loader() {                   // one chunk of the first file that is not read yet
        for (int i = 0; i < int(tasks.size()); ++i) {
            Task& t = tasks[std::size_t(i)];
            if (!t.reading) continue;
            if (free == 0) return;
            const bool fails = t.closed || t.read >= t.f.read_fails_at;
            if (fails) {
                if (t.state != kFirst) queue.push_back({i, 0, false, false}), Drain();
                t.result = kFailed;
                t.reading = false;
                return;
            }
            const std::uint64_t n = std::min(kChunk, t.f.bytes - t.read);
            const bool first = t.read == 0;
            queue.push_back({i, n, first, t.read <= t.f.bad_at && t.f.bad_at < t.read + n});
            t.state = kQueued;
            --free, ++pushes;
            t.read += n;
            if (t.read == t.f.bytes) t.reading = false;
            return;
        }
    }
    int Answer(Task& t, Step s) {
        if (s == Step::kOriginal) {
            ++t.originals;
            if (!t.f.original_bad) return t.whole = true, 1;
            s = t.stream.Damaged(t.f.then);
        }
        if (s == Step::kLeaveOut) return t.left_out = true, t.result = kCancelled, 1;
        return 0;
    }
    int AtOnce(Task& t) {
        if (t.f.plan == Plan::kOriginal) return ++t.originals, t.whole = true, 1;
        if (t.f.plan == Plan::kLeaveOut) return t.left_out = true, t.result = kCancelled, 1;
        return 0;
    }
    void PostProcessor() {            // one chunk
        if (queue.empty() || stopped) return;
        const Item it = queue.front();
        queue.pop_front();
        Task& t = tasks[std::size_t(it.task)];
        if (it.bytes == 0) {
            if (!t.unit) stopped = true;  // 0x20DA5E0
            t.unit = false;
            return;
        }
        ++free;
        if (it.first) {
            t.unit = true;
            t.stream.Begin(t.f.bytes, t.f.claims ? t.f.claims : t.f.bytes);
        }
        if (!t.unit) return;          // 0x20DA6E3
        t.state = kWorking;
        const Step s = t.stream.Take(it.bytes);
        int r = 0;
        if (s != Step::kUnpack) {
            r = Answer(t, s);
        } else if (it.bad || t.stream.RanOut()) {
            // the last good chunk completes a file; a bad one, or one that leaves the file wanting, is damage
            const bool complete = !it.bad && !t.f.ends_early;
            if (complete) r = 1, t.whole = true;
            else r = at_once ? AtOnce(t) : Answer(t, t.stream.Damaged(t.f.plan));
        } else if (!t.reading && !Queued(it.task)) {
            r = t.f.ends_early ? 0 : 1;
            t.whole = r != 0;
        }
        if (r) t.unit = false, t.state = kDone;
    }
    bool Queued(int task) const {
        for (const Item& i : queue) if (i.task == task) return true;
        return false;
    }
    void Drain() { while (!queue.empty() && !stopped) PostProcessor(); }
    void Tasks() {
        for (Task& t : tasks) {
            if (t.finished) continue;
            if (t.result != kNoResult || t.state == kDone) t.closed = true, t.finished = true;
        }
    }
    End Run(int loader_steps, int pp_steps, int poll_every) {
        for (int i = 0; i < 5000 && !stopped; ++i) {
            for (int k = 0; k < loader_steps && !stopped; ++k) Loader();
            for (int k = 0; k < pp_steps && !stopped; ++k) PostProcessor();
            if (i % poll_every == 0) Tasks();
            bool all = queue.empty();
            for (const Task& t : tasks) all &= t.finished && !t.reading;
            if (all) break;
        }
        if (stopped) return End::kGameStops;
        for (const Task& t : tasks) if (!t.finished) return End::kWaits;
        return End::kFinished;
    }
};

Model Make(std::vector<File> files, bool at_once = false) {
    Model m;
    m.at_once = at_once;
    for (const File& f : files) {
        m.tasks.emplace_back();
        m.tasks.back().f = f;
    }
    return m;
}
struct Speed { int loader, pp, poll; };
const Speed kSpeeds[] = {{1, 1, 1}, {1, 1, 50}, {1, 8, 1}, {1, 8, 50}, {1000, 1, 1}, {1000, 1, 50}, {3, 1, 7}};

File Bad(std::uint64_t bytes, std::uint64_t at, Plan plan) {
    File f;
    f.bytes = bytes, f.bad_at = at, f.plan = plan;
    return f;
}
constexpr std::uint64_t kMiB = 1 << 20;
}  // namespace

int main() {
    // Whole files: every chunk goes to the game's own unpacking, whatever the header or the loader says of the length.
    for (const std::uint64_t n : {std::uint64_t(100), kChunk, kChunk + 1, 20 * kMiB}) {
        Stream s;
        s.Begin(n, n);
        for (std::uint64_t at = 0; at < n; at += kChunk) assert(s.Take(std::min(kChunk, n - at)) == Step::kUnpack);
        for (const Speed& v : kSpeeds) {
            File f;
            f.bytes = n;
            Model m = Make({f, f});
            assert(m.Run(v.loader, v.pp, v.poll) == End::kFinished && m.tasks[0].whole && !m.tasks[0].left_out && !m.tasks[0].originals);
            assert(m.free == kPool);
        }
    }

    // Beta 1 as it was, early damage in a 20 MiB file with chunks still coming: the converted copy's load never ends, the picture
    // file stops the game.
    {
        int waits = 0, stops = 0;
        for (const Speed& v : kSpeeds) {
            Model c = Make({Bad(20 * kMiB, 100000, Plan::kOriginal)}, true), p = Make({Bad(20 * kMiB, 100000, Plan::kLeaveOut)}, true);
            waits += c.Run(v.loader, v.pp, v.poll) == End::kWaits;
            stops += p.Run(v.loader, v.pp, v.poll) == End::kGameStops;
        }
        std::printf("the old answer at the damaged chunk: %d of 7 converted loads never end, %d of 7 picture loads stop the game\n", waits, stops);
        assert(waits > 0 && stops > 0);
    }

    // Now: both end with the file's last chunk, at every speed and wherever the damage sits, and every buffer is back.
    for (const std::uint64_t bytes : {std::uint64_t(500), kChunk, 3 * kMiB + 17, 20 * kMiB}) {
        for (const std::uint64_t at : {std::uint64_t(0), bytes / 10, bytes / 2, bytes - 1}) {
            for (const Speed& v : kSpeeds) {
                Model c = Make({Bad(bytes, at, Plan::kOriginal)});
                assert(c.Run(v.loader, v.pp, v.poll) == End::kFinished && c.tasks[0].whole && c.tasks[0].originals == 1);
                assert(c.tasks[0].read == bytes && c.free == kPool);
                Model p = Make({Bad(bytes, at, Plan::kLeaveOut)});
                assert(p.Run(v.loader, v.pp, v.poll) == End::kFinished && p.tasks[0].left_out && !p.tasks[0].whole);
                assert(p.tasks[0].read == bytes && p.free == kPool);
                // The game cannot go on without it: the load waits, and the loader's buffers are free for the others.
                File whole;
                whole.bytes = 20 * kMiB;
                Model h = Make({Bad(bytes, at, Plan::kHold), whole});
                assert(h.Run(v.loader, v.pp, v.poll) == End::kWaits && !h.tasks[0].finished && h.tasks[1].whole && h.free == kPool);
            }
        }
    }

    // The original is damaged too: a picture file is left out, any other waits.
    for (const Speed& v : kSpeeds) {
        File f = Bad(20 * kMiB, 100000, Plan::kOriginal);
        f.original_bad = true;
        Model p = Make({f});
        assert(p.Run(v.loader, v.pp, v.poll) == End::kFinished && p.tasks[0].left_out && p.tasks[0].originals == 1);
        f.then = Plan::kHold;
        Model h = Make({f});
        assert(h.Run(v.loader, v.pp, v.poll) == End::kWaits && h.tasks[0].originals == 1 && h.free == kPool);
    }

    // A read that fails (or a cancel) between the damage and the end: the stream still has its unit to close.
    for (const Speed& v : kSpeeds) {
        for (const Plan plan : {Plan::kOriginal, Plan::kLeaveOut, Plan::kHold}) {
            File f = Bad(20 * kMiB, 100000, plan);
            f.read_fails_at = 10 * kMiB;
            Model m = Make({f});
            assert(m.Run(v.loader, v.pp, v.poll) == End::kFinished && m.tasks[0].result == kFailed && !m.tasks[0].unit);
            assert(!m.tasks[0].originals && !m.tasks[0].left_out);
        }
    }

    // Two damaged files at once.
    for (const Speed& v : kSpeeds) {
        Model m = Make({Bad(20 * kMiB, 100000, Plan::kOriginal), Bad(16 * kMiB, 5, Plan::kLeaveOut), Bad(kMiB, kMiB - 1, Plan::kOriginal)});
        assert(m.Run(v.loader, v.pp, v.poll) == End::kFinished);
        assert(m.tasks[0].originals == 1 && m.tasks[1].left_out && m.tasks[2].originals == 1 && m.free == kPool);
    }

    // The data ends early without a bad step: noticed with the last chunk. Not when the header promises more than the loader reads.
    for (const Speed& v : kSpeeds) {
        File f = Bad(3 * kMiB, ~0ull, Plan::kLeaveOut);
        f.ends_early = true;
        Model m = Make({f});
        assert(m.Run(v.loader, v.pp, v.poll) == End::kFinished && m.tasks[0].left_out);
    }
    {
        Stream s;
        s.Begin(1000, 1000);
        assert(s.Take(999) == Step::kUnpack && !s.RanOut());
        assert(s.Take(1) == Step::kUnpack && s.RanOut());
        s.Begin(1000, 1001);
        assert(s.Take(1000) == Step::kUnpack && !s.RanOut());
        s.Begin(1000, 10);  // a header that promises less
        assert(s.Take(10) == Step::kUnpack && !s.RanOut());
        s.Begin(0, 1000);   // the loader's length is not known: never guessed as "too early", the header's ends a damaged one
        assert(s.Take(1000) == Step::kUnpack && !s.RanOut());
        s.Begin(0, 1000);
        assert(s.Take(400) == Step::kUnpack && s.Damaged(Plan::kLeaveOut) == Step::kMore && s.Take(600) == Step::kLeaveOut);
        s.Begin(500, 500);  // the unit's next file starts clean
        assert(s.plan() == Plan::kNone && s.Take(400) == Step::kUnpack);
    }

    // Out of memory, a wrong call and "no progress" are not the file's fault.
    assert(DamagedCode(-3) && DamagedCode(2));
    assert(!DamagedCode(-4) && !DamagedCode(-2) && !DamagedCode(-5) && !DamagedCode(0) && !DamagedCode(1));

    std::puts("damaged-stream-test: ok");
    return 0;
}
