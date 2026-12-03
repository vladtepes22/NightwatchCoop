// SPDX-License-Identifier: GPL-3.0-or-later
#include "prepared_assets.h"
#include "engine_state.h"
#include <cstdlib>
#include <filesystem>
#include <string>

extern "C" int runtime_file_translate(const char*, char*, std::size_t);
extern "C" int runtime_file_mount(const char*, const char*);

namespace BbEngine {
namespace fs = std::filesystem;

bool MountPrepared(const char* relative, const char* assets, const char* game, const char* what) {
    std::error_code error;
    const std::string asset = std::string(assets) + "/" + relative;
    if (!fs::is_regular_file(asset, error)) {
        host_log("%s: not prepared (the starter could not edit it)", what);
        return false;
    }
    const std::string guest = std::string("/app0/") + relative;
    char resolved[512]{};
    const char* merged = std::getenv("BB_GAME_MERGED");
    const bool games = !runtime_file_translate(guest.c_str(), resolved, sizeof resolved) &&
                       (fs::equivalent(resolved, fs::path(game) / relative, error) ||
                        (merged && *merged && fs::equivalent(resolved, fs::path(merged) / relative, error)));
    if (!games) {
        host_log("%s: loads from elsewhere than the prepared copy's source", what);
        return false;
    }
    return runtime_file_mount(guest.c_str(), asset.c_str()) == 0;
}

bool PreparedMounted(const char* relative, const char* assets) {
    std::error_code error;
    char resolved[512]{};
    const std::string guest = std::string("/app0/") + relative;
    return !runtime_file_translate(guest.c_str(), resolved, sizeof resolved) &&
           fs::equivalent(resolved, fs::path(assets) / relative, error);
}
}
