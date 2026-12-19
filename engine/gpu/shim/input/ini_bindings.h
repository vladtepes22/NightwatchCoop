// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace BbInputConfig {
using Items = std::vector<std::pair<std::string, std::string>>;
using ReadBindings = void (*)(Items&);
inline ReadBindings read_bindings = nullptr;
inline Items saved_bindings;

inline void RegisterBindings(ReadBindings read) {
    read_bindings = read;
    saved_bindings.clear();
    if (read) read(saved_bindings);
}
// Nightwatch: the controller buttons' pad.<button>= lines (the Settings screen's Controller Buttons rows).
inline void (*append_pad)(Items& lines) = nullptr;

inline Items Append(Items& lines) {
    // The launcher can edit the file while we play. Only claim actions changed
    // in game since loading or successfully saving the fixed-order action list.
    Items current;
    if (read_bindings) read_bindings(current);
    for (std::size_t i = 0; i < current.size(); ++i) {
        if (i >= saved_bindings.size() || current[i] != saved_bindings[i])
            lines.push_back(current[i]);
    }
    if (append_pad) append_pad(lines);
    return current;
}
}
