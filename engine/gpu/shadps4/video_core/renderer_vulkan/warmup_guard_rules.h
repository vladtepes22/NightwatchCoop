// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// bbport: what the start's warm-up (PipelineCache::WarmUp, vk_pipeline_serialization.cpp) does after a
// start that ended in it, kept apart for the native test (tests/test_permutation_fill.cpp).
#include <charconv>
#include <string>
#include <string_view>

namespace Vulkan::WarmupGuard {

/// From this many ended starts on the warm-up stays off with this driver and engine build. The first
/// one only leaves out the pipelines that were being built and goes on one thread: NVIDIA's compiler
/// on RTX 50 cards may crash with several threads at it (seen by BB Vulkan's players), and one bad
/// pipeline must not cost a player all the others.
inline constexpr unsigned MostEnded = 2;

/// warmup.off: the driver and engine build, then how many starts ended in the warm-up. A file of an
/// older engine has the first line only (its build differs, so it counts nothing here).
struct State {
    unsigned ended = 0;

    bool Off() const {
        return ended >= MostEnded;
    }
    bool OneThread() const {
        return ended != 0;
    }
};

inline std::string_view TakeLine(std::string_view& text) {
    const auto end = text.find('\n');
    auto line = text.substr(0, end);
    text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.remove_suffix(1);
    }
    return line;
}

/// The state at this start: `text` is what warmup.off holds (empty: no file), `id` this driver and
/// engine build, `ended_now` whether the last start ended in the warm-up.
inline State Next(std::string_view text, std::string_view id, bool ended_now) {
    State state;
    if (TakeLine(text) == id) {
        const auto count = TakeLine(text);
        if (std::from_chars(count.data(), count.data() + count.size(), state.ended).ec != std::errc{}) {
            state.ended = MostEnded; // no readable count: as an engine that stopped at the first
        }
    }
    state.ended += ended_now;
    return state;
}

inline std::string Text(const State& state, std::string_view id) {
    return std::string(id) + '\n' + std::to_string(state.ended) + '\n';
}

} // namespace Vulkan::WarmupGuard
