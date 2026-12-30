// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "common.h"

#include <functional>

namespace start {

std::string VerifyExecutable(const fs::path& elf);
fs::path PrepareMirror(const fs::path& game, const fs::path& elf, const fs::path& cache);
fs::path PrepareMenuAssets(const fs::path& game, const fs::path& elf, const fs::path& cache, const fs::path& tool,
                           bool rebirth);

std::vector<std::pair<std::string, fs::path>> PrepareEffectFixes(const fs::path& game, const fs::path& cache,
                                                                 std::vector<std::string>& notes);

/// `seen` gets the output piece by piece as it comes (only with `output`). With `quiet_ms` the program and what it
/// started are ended when it prints nothing for that long (time the PC sleeps does not count), and they end with
/// this process; the result is then kQuietExit.
inline constexpr int kQuietExit = 1460;
int RunProgram(const fs::path& program, const std::vector<std::wstring>& arguments, std::string* output = nullptr,
               void* log = nullptr, const std::function<void(std::string_view)>& seen = {},
               std::uint64_t quiet_ms = 0);
std::wstring CommandLine(const fs::path& program, const std::vector<std::wstring>& arguments);

}
