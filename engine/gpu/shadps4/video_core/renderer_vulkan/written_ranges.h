// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// bbport BB_FRONT_UPLOADS (front_upload_rule.h): the buffer ranges written by commands recorded
// in the open submission (Runtime::AccessBuffer with a write access), by buffer. A front upload
// reads its source before those commands run, so it may not read a range written here.
//
// Ranges are half-open [start, end). The table belongs to one submission tick: a note or a
// question for another tick starts it again. Past Max notes in one submission every range counts
// as written (a bounded table; the uploads then stay in line until the next submission).
//
// Plain logic: tests/test_front_upload_rule.cpp.

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Vulkan {

class WrittenRanges {
public:
    static constexpr std::size_t Max = 8192;

    void Note(std::uint64_t resource, std::uint64_t start, std::uint64_t end, std::uint64_t tick) {
        if (tick != tick_) {
            ranges_.clear();
            count_ = 0;
            tick_ = tick;
        }
        if (count_ > Max) {
            return; // everything counts as written
        }
        ++count_;
        auto& list = ranges_[resource];
        // Writes often continue the last one (ring allocations, consecutive copies).
        if (!list.empty() && list.back().second == start) {
            list.back().second = end;
            return;
        }
        list.emplace_back(start, end);
    }

    /// Whether a command of the submission of `tick` wrote any byte of [start, end).
    [[nodiscard]] bool Written(std::uint64_t resource, std::uint64_t start, std::uint64_t end,
                               std::uint64_t tick) const {
        if (tick != tick_ || count_ == 0) {
            return false; // nothing written since the submission began
        }
        if (count_ > Max) {
            return true;
        }
        const auto it = ranges_.find(resource);
        if (it == ranges_.end()) {
            return false;
        }
        for (const auto& [from, to] : it->second) {
            if (from < end && start < to) {
                return true;
            }
        }
        return false;
    }

private:
    std::uint64_t tick_ = 0;
    std::size_t count_ = 0;
    std::unordered_map<std::uint64_t, std::vector<std::pair<std::uint64_t, std::uint64_t>>> ranges_;
};

} // namespace Vulkan
