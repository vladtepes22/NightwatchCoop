// SPDX-License-Identifier: GPL-3.0-or-later
// The count of shaders compiled before the game starts, on its way to the launcher's splash:
// bb-shader-lab prints "@PROGRESS done total" as it works, bb-start passes it on as
// "Shader progress: done / total" and "Shader progress: none" at the end of a run. Both only with
// BB_SHADER_PROGRESS=1, which the launcher sets; it reads the lines in Core/ShaderProgress.cs and
// keeps them out of the log.
#pragma once
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace shaderprogress {

inline bool Wanted() {
    const char* value = std::getenv("BB_SHADER_PROGRESS");
    return value && !std::strcmp(value, "1");
}

/// Whole lines out of output that arrives in pieces.
class Lines {
public:
    template <typename F>
    void Feed(std::string_view piece, F&& line) {
        while (!piece.empty()) {
            const std::size_t end = piece.find('\n');
            rest_.append(piece.substr(0, end));
            if (end == std::string_view::npos) return;
            if (!rest_.empty() && rest_.back() == '\r') rest_.pop_back();
            line(std::string_view(rest_));
            rest_.clear();
            piece.remove_prefix(end + 1);
        }
    }

private:
    std::string rest_;
};

inline constexpr std::string_view LabPrefix = "@PROGRESS ";

/// "@PROGRESS done total"; false for any other line and for a count that makes no sense.
inline bool Parse(std::string_view line, std::uint64_t& done, std::uint64_t& total) {
    if (line.substr(0, LabPrefix.size()) != LabPrefix) return false;
    const char* at = line.data() + LabPrefix.size();
    const char* const end = line.data() + line.size();
    const auto first = std::from_chars(at, end, done);
    if (first.ec != std::errc{} || first.ptr == end || *first.ptr != ' ') return false;
    const auto second = std::from_chars(first.ptr + 1, end, total);
    return second.ec == std::errc{} && second.ptr == end && total > 0 && done <= total;
}

/// One run's counts for the launcher: the first and the last one always, the others at most every
/// IntervalMs, never backwards.
class Relay {
public:
    static constexpr std::uint64_t IntervalMs = 100;

    explicit Relay(std::function<void(const std::string&)> write) : write_(std::move(write)) {}

    void Take(std::string_view line, std::uint64_t now_ms) {
        std::uint64_t done = 0, total = 0;
        if (!Parse(line, done, total)) return;
        if (said_ && total == total_ && (done <= done_ || (done < total && now_ms - at_ < IntervalMs))) return;
        said_ = true;
        done_ = done;
        total_ = total;
        at_ = now_ms;
        write_("Shader progress: " + std::to_string(done) + " / " + std::to_string(total) + "\n");
    }

    /// The run is over, however it ended.
    void End() {
        if (said_) write_("Shader progress: none\n");
        said_ = false;
    }

private:
    std::function<void(const std::string&)> write_;
    bool said_ = false;
    std::uint64_t done_ = 0, total_ = 0, at_ = 0;
};

}
