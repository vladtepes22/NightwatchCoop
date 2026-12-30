// SPDX-License-Identifier: GPL-3.0-or-later
// The shader count for the launcher's splash (start/shader_progress.h): lines out of pieces, what counts as
// a count, how often it is passed on.
#include <cstdio>
#include <string>
#include <vector>

#include "start/shader_progress.h"

int main() {
    using namespace shaderprogress;
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    {
        Lines lines;
        std::vector<std::string> got;
        const auto take = [&](std::string_view line) { got.emplace_back(line); };
        lines.Feed("\n@PROG", take);
        lines.Feed("RESS 3 9\r\nShader ca", take);
        lines.Feed("che: x\n@PROGRESS 4", take);
        expect(got == std::vector<std::string>{"", "@PROGRESS 3 9", "Shader cache: x"}, "lines split over pieces");
    }
    std::uint64_t done = 0, total = 0;
    expect(Parse("@PROGRESS 412 941", done, total) && done == 412 && total == 941, "a count");
    expect(Parse("@PROGRESS 0 1", done, total), "the start of a run");
    for (const char* bad : {"", "@PROGRESS ", "@PROGRESS 4", "@PROGRESS 4 ", "@PROGRESS 5 4", "@PROGRESS 0 0", "@PROGRESS -1 4",
                            "@PROGRESS 1 4 x", "Shader cache: 4 shaders"})
        expect(!Parse(bad, done, total), bad);

    std::vector<std::string> out;
    Relay relay([&](const std::string& line) { out.push_back(line); });
    relay.End();
    relay.Take("Shader cache: nothing", 1000);
    expect(out.empty(), "a run with nothing to compile says nothing");
    for (std::uint64_t i = 0; i <= 5000; ++i) relay.Take("@PROGRESS " + std::to_string(i) + " 5000", 1000 + i);
    expect(out.size() == 51, "5000 shaders in 5 s: at most ten lines a second");
    expect(!out.empty() && out.front() == "Shader progress: 0 / 5000\n" && out.back() == "Shader progress: 5000 / 5000\n",
           "the first and the last count are always passed on");
    const auto before = out.size();
    relay.Take("@PROGRESS 40 5000", 99999);
    expect(out.size() == before, "never backwards");
    relay.End();
    relay.End();
    expect(out.size() == before + 1 && out.back() == "Shader progress: none\n", "one end per run");

    out.clear();
    Relay early([&](const std::string& line) { out.push_back(line); });
    for (std::uint64_t t = 0; t < 1000; t += 50) early.Take("@PREPARE", 5000 + t);
    expect(out == std::vector<std::string>(5, "Shader progress: preparing\n"), "preparing at once, then five times a second");
    early.Take("@PREPARE 5 4", 5798);
    early.Take("@PREPAREDNESS", 5799);
    expect(out.size() == 5, "no step");
    early.Take("@PREPARE 3 40", 6000);
    expect(out.back() == "Shader progress: preparing 3 / 40\n", "a step of the list it goes through");
    early.Take("@PROGRESS 0 9", 6010);
    expect(out.back() == "Shader progress: 0 / 9\n", "the first count right after it");
    early.Take("@PREPARE", 6100);
    expect(out.back() == "Shader progress: 0 / 9\n", "a count was sign enough");
    early.Take("@PREPARE", 6300);
    early.Take("@PROGRESS 1 9", 6450);
    expect(out[out.size() - 2] == "Shader progress: preparing\n" && out.back() == "Shader progress: 1 / 9\n", "work between counts");
    early.End();
    expect(out.back() == "Shader progress: none\n", "the end after it");
    if (!failures) std::printf("shader progress: ok\n");
    return failures ? 1 : 0;
}
