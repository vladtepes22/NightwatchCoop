// SPDX-License-Identifier: GPL-3.0-or-later
// What happens to a packed game file whose data turns out damaged while a post-processor unpacks it (bbport_load_speed.cpp,
// clinic NW-9c4f91d). Pure rules, unit-tested in tests/test_damaged_stream.cpp.
//
// The file loader hands a file over in 64 KiB chunks and does not know that one was bad: it reads on to the end. Until it
// has, the stream's unit must stay open:
//  - every chunk pushed sets the task's unpack state back to "queued" (0x20DAD4B). A stream called complete earlier has
//    lost that word: nobody sets it to "done" again and the load waits for ever;
//  - a task that ends earlier closes the file under the loader, whose failed read then closes a stream that has no unit:
//    the game's own check stops the game (0x20DA5E0).
// So the chunks that still come are taken and dropped (their buffers go back to the loader's pool at once), and the stream
// ends with its last one.
#pragma once

#include <algorithm>
#include <cstdint>

namespace bbport::damaged {

enum class Plan {
    kNone,      // nothing wrong so far
    kOriginal,  // the converted copy is damaged: the original is unpacked in its place
    kLeaveOut,  // only picture: the game goes on without it
    kHold,      // the game cannot safely go on without it: the load waits
};

enum class Step {
    kUnpack,    // the game's own unpacking gets this chunk
    kMore,      // drop the chunk, "more to come"
    kOriginal,  // the last chunk: unpack the original now, then "complete"
    kLeaveOut,  // the last chunk: a cancelled stream, "complete"
};

class Stream {
public:
    /// A file's first chunk. `asked`: the bytes the loader reads for it (0 = not known); `by_header`: what its own header says.
    void Begin(std::uint64_t asked, std::uint64_t by_header) {
        asked_ = asked;
        by_header_ = by_header;
        taken_ = 0;
        plan_ = Plan::kNone;
    }
    /// Every chunk, the first too, before anything is done with it.
    Step Take(std::uint64_t bytes) {
        taken_ += bytes;
        return plan_ == Plan::kNone ? Step::kUnpack : Next();
    }
    /// This chunk was bad (or, at the end, the original too): the answer for it.
    Step Damaged(Plan plan) {
        plan_ = plan;
        return Next();
    }
    /// The unpacking wants more, but there is no more: the data ends too early. Only when both lengths agree on it.
    bool RanOut() const {
        const std::uint64_t all = std::max(asked_, by_header_);
        return plan_ == Plan::kNone && asked_ != 0 && taken_ >= all;
    }
    Plan plan() const { return plan_; }

private:
    /// The loader has nothing left to hand over.
    bool Last() const { return taken_ >= (asked_ ? asked_ : by_header_); }
    Step Next() const {
        if (plan_ == Plan::kHold || !Last()) return Step::kMore;
        return plan_ == Plan::kOriginal ? Step::kOriginal : Step::kLeaveOut;
    }

    std::uint64_t asked_ = 0, by_header_ = 0, taken_ = 0;
    Plan plan_ = Plan::kNone;
};

/// zlib's codes for damaged data: bad data, or a dictionary asked for that no game file has. Not out of memory (-4), a
/// wrong call (-2) or no progress (-5): the file is not to blame.
constexpr bool DamagedCode(std::int64_t rc) { return rc == -3 || rc == 2; }

}  // namespace bbport::damaged
