// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_status.h"
#include "engine_state.h"
#include "../gamedata/fmg.h"
#include "../net/bbnet_internal.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>

namespace BbEngine::GameStatus {
namespace {
using Clock = std::chrono::steady_clock;

constexpr std::size_t kGaugeLoad = 0x131ef44;
constexpr std::uint8_t kGaugeLoadBytes[] = {0x4c, 0x8b, 0x3d, 0x2d, 0x39, 0x24, 0x04};
constexpr std::size_t kGaugeStore = 0x131ef59;
constexpr std::uint8_t kGaugeStoreBytes[] = {0x48, 0x63, 0xcb, 0x8b, 0x40, 0x08, 0x48, 0x8d, 0x0c,
                                             0x89, 0x41, 0x89, 0x84, 0x8f, 0x5c, 0x16, 0x00, 0x00};
constexpr std::size_t kGaugeSlot = 0x5562878;
constexpr std::size_t kBossId = 0x1658, kBossTarget = 0x165c, kBossStride = 0x14;
constexpr int kBossSlots = 3;
constexpr auto kPoll = std::chrono::seconds(1);
constexpr auto kMinGap = std::chrono::seconds(5);

bool g_on = false;
std::uint64_t g_gauge_slot = 0;
Clock::time_point g_next{}, g_said_at{};

struct Status {
    std::uint32_t map = 0;
    std::int32_t boss = -1;
    std::int64_t level = 0, echoes = 0, insight = 0;
    std::string name;  // Nightwatch: the boss's English name as the game's own text has it ("" unknown)
    bool present = false;
    bool operator==(const Status&) const = default;
};
Status g_said{};

template <typename T> bool Peek(std::uint64_t at, T* out) {
    return at && host_read_safe(reinterpret_cast<const void*>(at), out, sizeof(T));
}

bool Matches(const std::uint8_t* image, std::size_t size, std::size_t at, std::span<const std::uint8_t> bytes) {
    return at <= size && bytes.size() <= size - at && std::memcmp(image + at, bytes.data(), bytes.size()) == 0;
}

// Nightwatch: the names on boss health bars (NpcName ids) in English, from the "NPC名" FMG of msg/engus/item.msgbnd.dcx
// as the game loads it: a mod's file first (bb-start's BB_MOD_FILES list where the drive takes no links, else the
// merged /app0 folder that holds it), then the game's own. Read once, on a thread of its own, when a world is first up.
std::mutex g_names_mu;
std::unordered_map<std::int32_t, std::string> g_names;  // under g_names_mu
bool g_names_started = false;

std::string Fold(std::string s) {
    for (char& c : s) c = c == '\\' ? '/' : (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return s;
}

/// A mod's file for an /app0 path ("dvdroot_ps4/msg/..."), "" when the mods list does not name it.
std::string ModFile(const std::string& rel) {
    const char* list = std::getenv("BB_MOD_FILES");
    if (!list || !*list) return {};
    std::ifstream in(list, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto tab = line.find('\t');
        if (tab != std::string::npos && Fold(line.substr(0, tab)) == rel) return line.substr(tab + 1);
    }
    return {};
}

/// The text as one clean line: control characters become spaces, the ends trimmed, at most 100 bytes.
std::string OneLine(std::string s) {
    for (char& c : s) if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    const auto b = s.find_first_not_of(' '), e = s.find_last_not_of(' ');
    s = b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    if (s.size() > 100) s.resize(100);
    return s;
}

void LoadNames() {
    try {
        const std::string app0 = bbnet::settings().app0;
        for (const char* lang : {"engus", "enggb"}) {
            const std::string rel = std::string("dvdroot_ps4/msg/") + lang + "/item.msgbnd.dcx";
            std::string path = ModFile(rel);
            if (path.empty() && !app0.empty()) path = app0 + "/" + rel;
            auto names = bbdata::ReadMsgbndFmg(path, "NPC名");
            if (names.empty()) continue;
            for (auto& [id, text] : names) text = OneLine(text);
            const std::size_t n = names.size();
            {
                std::lock_guard lk(g_names_mu);
                g_names = std::move(names);
            }
            host_log("Game status: %zu boss names (%s)", n, lang);
            return;
        }
        host_log("Game status: no English boss names found (the launcher's list names the bosses)");
    } catch (...) {
        host_log("Game status: the boss names could not be read (the launcher's list names the bosses)");
    }
}

std::string NameOf(std::int32_t id) {
    if (id <= 0) return {};
    std::lock_guard lk(g_names_mu);
    const auto it = g_names.find(id);
    return it == g_names.end() ? std::string() : it->second;
}

std::int32_t Boss() {
    std::uint64_t gauge = 0;
    if (!Peek(g_gauge_slot, &gauge) || gauge < 0x10000) return -1;
    for (int i = 0; i < kBossSlots; ++i) {
        std::int32_t target = -1, id = -1;
        if (Peek(gauge + kBossTarget + i * kBossStride, &target) && target != -1 &&
            Peek(gauge + kBossId + i * kBossStride, &id) && id > 0)
            return id;
    }
    return -1;
}

Status Read() {
    Status s;
    std::uint32_t map = 0;
    if (!world_player_block(&map) || !player_stat_get("level", &s.level) || s.level < 1 || s.level > 999 ||
        !player_stat_get("echoes", &s.echoes) || !player_stat_get("insight", &s.insight))
        return s;
    s.present = true;
    s.map = map;
    s.boss = Boss();
    s.name = NameOf(s.boss);
    return s;
}

void Say(const Status& s, Clock::time_point now) {
    g_said = s;
    g_said_at = now;
    if (!s.present) {
        std::printf("Game status: none\n");
        return;
    }
    // Nightwatch: the boss's name last (", name <text>"), only when the game's text has one.
    std::printf("Game status: map %08x, boss %d, level %lld, echoes %lld, insight %lld%s%s\n", s.map, s.boss,
                static_cast<long long>(s.level), static_cast<long long>(s.echoes), static_cast<long long>(s.insight),
                s.name.empty() ? "" : ", name ", s.name.c_str());
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    const char* on = std::getenv("LANTERN_GAME_STATUS");
    if (on && on[0] == '0') {
        host_log("Game status: off (LANTERN_GAME_STATUS=0)");
        return false;
    }
    if (!Matches(image, size, kGaugeLoad, kGaugeLoadBytes) || !Matches(image, size, kGaugeStore, kGaugeStoreBytes)) {
        host_log("Game status off: the boss gauge differs from 1.09");
        return false;
    }
    g_gauge_slot = reinterpret_cast<std::uint64_t>(image + kGaugeSlot);
    g_on = true;
    host_log("Game status: area, boss, level, Blood Echoes and Insight for the launcher's Discord status");
    return true;
}

void Tick() {
    if (!g_on) return;
    const auto now = Clock::now();
    if (now < g_next) return;
    g_next = now + kPoll;
    const Status s = Read();
    if (s.present && !g_names_started) {
        g_names_started = true;
        std::thread(LoadNames).detach();
    }
    if (s == g_said) return;
    const bool place = s.present != g_said.present || s.map != g_said.map || s.boss != g_said.boss || s.name != g_said.name ||
                       s.level != g_said.level;
    if (place || now - g_said_at >= kMinGap) Say(s, now);
}
}
