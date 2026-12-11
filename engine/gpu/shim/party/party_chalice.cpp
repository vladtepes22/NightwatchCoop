// SPDX-License-Identifier: GPL-3.0-or-later
// Chalice Dungeons in party play: the local game's dungeon (party_chalice.h).
#include "party_chalice.h"

#include "net/json.h"

#include <algorithm>
#include <iterator>

namespace coop::chalice {

bool IsChaliceGoods(std::uint32_t goods_id) {
    return std::binary_search(std::begin(kChaliceGoods), std::end(kChaliceGoods), goods_id);
}

std::string GoodsToJsonText(const std::vector<std::uint32_t>& ids) {
    json::Value v = json::Value::make_object();
    json::Value a = json::Value::make_array();
    for (std::uint32_t id : ids) {
        a.push(id);
    }
    v.set("goods", a);
    return json::dump(v, 0);
}

bool GoodsFromJsonText(const std::string& text, std::vector<std::uint32_t>* out, std::string* error) {
    json::Value v;
    std::string err;
    if (!json::parse(text, v, err) || v.type != json::Value::Type::Object) {
        if (error) *error = err.empty() ? "not an object" : err;
        return false;
    }
    const json::Value* a = v.find("goods");
    if (!a || a->type != json::Value::Type::Array || a->array.size() > 64) {
        if (error) *error = "goods: not an array of at most 64";
        return false;
    }
    out->clear();
    for (const json::Value& x : a->array) {
        if (x.type == json::Value::Type::Number && x.number >= 0 && x.number < 100000 &&
            IsChaliceGoods(static_cast<std::uint32_t>(x.number)) &&
            std::find(out->begin(), out->end(), static_cast<std::uint32_t>(x.number)) == out->end()) {
            out->push_back(static_cast<std::uint32_t>(x.number));
        }
    }
    return true;
}

} // namespace coop::chalice

#ifndef BB_PARTY_CHALICE_NO_GAME
#include "coop_hooks.h"
#include "game_state.h"
#include "party_chalice_glyphdb.h"
#include "party_chalice_glyphs.h"
#include "party_chalice_merge.h"
#include "party_director.h"
#include "party_progress.h"
#include "party_status.h"
#include "seamless_rules.h"

#include "../bbport_game_menu.h"
#include "../bbport_settings.h"
#include "../net/bbnet_internal.h"
#include "../net/from_api.h"
#include "../net/party_util.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <thread>
#include <sstream>
#include <cstdlib>
#include <string>
#include <cstring>
#include <cstring>
#include <mutex>

extern "C" int bbgpu_text_input_test_queue(const char* keys);

namespace coop::chalice {

namespace {

constexpr std::uint64_t kEventFlagManSlot = 0x553b100;
constexpr std::uint64_t kLoadModeOff = 0x80;

std::atomic<std::uint64_t> g_local{0};
std::atomic<std::uint32_t> g_here_goods{0};  // the chalice of the dungeon the game is in (CurrentDungeonGoods)
std::atomic<std::uint64_t> g_alias_real{0};   // the host's game ChannelId the board cannot hold ...
std::atomic<std::uint64_t> g_alias_board{0};  // ... and the id the board has the dungeon under
std::mutex g_mu;
std::vector<std::uint32_t> g_host_goods, g_host_pending, g_guest_goods;
bool g_host_dirty = false, g_guest_dirty = false;
std::deque<std::string> g_form_queue;  // guest: {"id":"N","form":"b64","cur":0|1} for the host's board
double g_host_sent_at = 0;

// The party's dungeon (host): the newest ritual of another member, offered at the host's altar as
// "Enter the party's dungeon" (menu item 262002 "Search by Chalice Glyph" renamed, its glyph
// confirmed in the ImeDialog without typing).
constexpr std::uint32_t kGlyphSearchText = 262002;
constexpr std::uint32_t kGlyphLength = 8;
std::string g_host_name;
char g_party_glyph[16] = {};               // "" when none (read by the ImeDialog)
char16_t g_party_label[64] = {};           // the altar menu item
char16_t g_party_help[160] = {};           // its help line
std::atomic<bool> g_party_dungeon{false};
std::atomic<bool> g_list_text{false};      // the altar item reads "Enter a party glyph" (the pick list is on)
std::atomic<bool> g_altar_auto{false};     // the glyph box took the party glyph: walk the rest

void CopyU16(char16_t* out, std::size_t cap, const std::string& text) {
    std::size_t n = 0;
    for (; n + 1 < cap && n < text.size(); ++n) out[n] = static_cast<unsigned char>(text[n]);
    out[n] = 0;
}

const char16_t* AltarText(std::uint32_t, std::uint32_t id, const char16_t* original) {
    if (id != kGlyphSearchText || !(g_party_dungeon.load(std::memory_order_acquire) || g_list_text.load(std::memory_order_acquire)) ||
        !original) {
        return nullptr;
    }
    // The same id names the menu item (short) and its help line (long), in two message tables.
    std::size_t len = 0;
    while (original[len] && len < 200) ++len;
    return len <= 40 ? g_party_label : g_party_help;
}

const char* PartyGlyph(std::uint32_t max_length) {
    if (max_length != kGlyphLength || !g_party_dungeon.load(std::memory_order_acquire)) {
        return nullptr;
    }
    // Only for the glyph box the altar opened (its menu shown within the last 20 s).
    const std::int64_t seen = BbGameMenu::LastLookupMs(kGlyphSearchText);
    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
    if (!seen || now - seen > 20000) {
        return nullptr;
    }
    std::printf("[coop] Party: chalice: the altar's glyph box gets the party dungeon's glyph %s\n", g_party_glyph);
    std::fflush(stdout);
    g_altar_auto.store(true, std::memory_order_release);
    return g_party_glyph;
}

double Seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---- The glyph pick list (CL-420d9f, docs/party/chalice.md 11) ----
// bbport.ini party_glyph_list (this player's own, off by default): the altar's "Search by Chalice Glyph" box opens
// with the party's glyphs to pick from (the host's own dungeons, the guests' sent over the party, the shipped
// patches/chalice_glyphs.json) above the keyboard; typing a code still works.
std::mutex g_list_mu;
std::vector<glyphs::Entry> g_list;        // rebuilt by the host's Tick
std::string g_list_choices;               // glyphs::EncodeChoices(g_list)
std::vector<glyphs::Curated> g_curated;
bool g_curated_loaded = false;
std::string g_test_glyph;                 // host_glyph=CODE: typed into the next glyph box
int g_test_pick = 0;                      // host_pick=N: the N-th row of the list picked (1-based)
int g_test_tabs = 0;                      // host_tabs=N: N tab switches (Right) before the pick
int g_test_wait_s = 0;                    // host_wait=N: the test keys come N seconds after the box opened (a slow pick)

// Noxde's community list (party_chalice_glyphdb.h): the launcher's cache, read when the switch is on.
std::vector<glyphdb::Entry> g_db;           // under g_list_mu
std::atomic<bool> g_db_ready{false};        // the cache holds entries (read from any thread)

bool DbOn() {
    return BbSettings::Get().chalice_glyphdb.load();
}

// The pick list is on for the party switch, or for the community list when its cache has entries (without a cache
// the feature is quietly absent).
bool ListOn() {
    return BbSettings::Get().party_glyph_list.load() || (DbOn() && g_db_ready.load(std::memory_order_acquire));
}

// "The list was offered in the altar's glyph box": set when that box opens with the list, cleared when it closes or
// another text box opens. (A 20 s window here made a slow pick silently do nothing: "no dungeons found".)
glyphs::GlyphBox g_box;

// The chalice goods ids the game's loaded EquipParamGoods holds, read once the param is loaded (never a table in the
// source). A community record whose goods id is not among them would make the game's dungeon generator write through
// a null table lookup (guest fault) and persist the bad slot.
std::set<std::uint32_t> g_goods;            // under g_list_mu
std::atomic<bool> g_goods_ready{false};

void LoadGoods() {
    if (g_goods_ready.load(std::memory_order_acquire)) return;
    std::set<std::uint32_t> ids;
    for (const auto& r : GameParamRows("EquipParamGoods", "EQUIP_PARAM_GOODS_ST")) ids.insert(r.first);
    if (ids.empty()) return;  // the params are not loaded yet: the community rows wait
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_goods = std::move(ids);
    g_goods_ready.store(true, std::memory_order_release);
}

// The glyph box the altar opened: its menu item was shown within the last 20 s (checked when the box OPENS).
bool GlyphBoxRecent() {
    const std::int64_t seen = BbGameMenu::LastLookupMs(kGlyphSearchText);
    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
    return seen && now - seen <= 20000;
}

std::string ReadWhole(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// patches/chalice_glyphs.json next to the game (BB_CHALICE_GLYPHS_FILE overrides), read once.
void LoadCurated() {
    if (g_curated_loaded) return;
    g_curated_loaded = true;
    std::vector<std::string> paths;
    if (const char* e = std::getenv("BB_CHALICE_GLYPHS_FILE"); e && e[0]) paths.push_back(e);
    for (const char* p : {"patches/chalice_glyphs.json", "../patches/chalice_glyphs.json", "../../patches/chalice_glyphs.json"}) paths.push_back(p);
    for (const std::string& p : paths) {
        const std::string text = ReadWhole(p);
        if (text.empty()) continue;
        std::string err;
        int skipped = 0;
        if (glyphs::ParseCurated(text, &g_curated, &err, &skipped)) {
            std::printf("[coop] Party: chalice: glyph list: %zu curated glyph(s) from %s (%d skipped)\n", g_curated.size(), p.c_str(), skipped);
        } else {
            g_curated.clear();
            std::printf("[coop] Party: chalice: glyph list: %s unusable (%s)\n", p.c_str(), err.c_str());
        }
        std::fflush(stdout);
        return;
    }
    std::printf("[coop] Party: chalice: glyph list: no patches/chalice_glyphs.json found\n");
    std::fflush(stdout);
}

// <user dir>/community/chalice_glyphs.json (BB_CHALICE_GLYPHDB_FILE overrides): the launcher writes it. Re-read when
// its time stamp changes (the launcher may refresh it while the game runs), looked for again every 30 s when missing.
void LoadDb() {
    static double next = 0;
    static std::filesystem::file_time_type seen{};
    static bool have_seen = false;
    const double now = Seconds();
    if (now < next) return;
    next = now + 30.0;
    // The launcher's cache only: nothing of the list ships with the game.
    std::vector<std::filesystem::path> candidates;
    if (const char* e = std::getenv("BB_CHALICE_GLYPHDB_FILE"); e && e[0]) {
        candidates.push_back(e);
    } else {
        std::string dir = bbnet::settings().user_dir;
        if (dir.empty()) {
            if (const char* u = std::getenv("BB_GPU_USER_DIR")) dir = u;
            else if (const char* u2 = std::getenv("BB_USER_DIR")) dir = u2;
            else dir = std::string(std::getenv("BB_DATA_DIR") ? std::getenv("BB_DATA_DIR") : ".") + "/user";
        }
        candidates.push_back(std::filesystem::path(dir) / "community" / "chalice_glyphs.json");
    }
    std::filesystem::path p;
    std::filesystem::file_time_type t{};
    for (const std::filesystem::path& c : candidates) {
        std::error_code ec;
        const auto ct = std::filesystem::last_write_time(c, ec);
        if (!ec) {
            p = c;
            t = ct;
            break;
        }
    }
    if (p.empty()) return;  // no cache and no snapshot: the feature stays absent
    if (have_seen && t == seen) return;
    seen = t;
    have_seen = true;
    const std::string text = ReadWhole(p.string());
    std::vector<glyphdb::Entry> db;
    std::string err;
    int skipped = 0;
    if (!glyphdb::ParseCache(text, &db, &err, &skipped)) {
        std::printf("[coop] Party: chalice: community glyph cache unusable (%s)\n", err.c_str());
        std::fflush(stdout);
        return;
    }
    std::printf("[coop] Party: chalice: community glyph cache: %zu glyph(s) (%d skipped)\n", db.size(), skipped);
    std::fflush(stdout);
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_db = std::move(db);
    g_db_ready.store(!g_db.empty(), std::memory_order_release);
}

// The ImeDialog opens: with the list on, the altar's glyph box gets the party's glyphs to pick from. The test
// aids queue their keys into the box here (host_glyph types a code, host_pick picks a row).
const char* GlyphChoices(std::uint32_t max_length) {
    g_box.Clear();  // a new text box: whatever was offered before is over
    if (max_length != glyphs::kGlyphLength || !GlyphBoxRecent()) return nullptr;
    std::string list;
    std::size_t rows = 0;
    {
        std::lock_guard<std::mutex> lk(g_list_mu);
        if (ListOn()) {
            list = g_list_choices;
            rows = g_list.size();
        }
        std::string keys;
        if (!g_test_glyph.empty()) {
            keys.assign(static_cast<std::size_t>(g_test_tabs), '\x04');  // tab switches first (host_tabs), then the code typed
            keys += g_test_glyph + "\n";
            g_test_tabs = 0;
            std::printf("[coop] Party: chalice: test: host_glyph %s typed into the glyph box (%zu list row(s)) after %d s\n", g_test_glyph.c_str(),
                        rows, g_test_wait_s);
            g_test_glyph.clear();
        } else if ((g_test_pick > 0 || g_test_tabs > 0) && rows > 0) {
            const int pick = g_test_pick > 0 ? g_test_pick : 1;
            keys.assign(static_cast<std::size_t>(g_test_tabs), '\x04');
            for (int i = 1; i < pick && i < static_cast<int>(rows); ++i) keys += '\x02';
            keys += '\n';
            std::printf("[coop] Party: chalice: test: host_pick %d (of %zu): %d tab(s) right, Down x%d, Enter, after %d s\n", pick, rows, g_test_tabs,
                        std::max(0, std::min(pick, static_cast<int>(rows)) - 1), g_test_wait_s);
            g_test_pick = 0;
            g_test_tabs = 0;
        }
        if (!keys.empty()) {
            if (g_test_wait_s > 0) {
                std::thread([keys, wait = g_test_wait_s] {
                    std::this_thread::sleep_for(std::chrono::seconds(wait));
                    bbgpu_text_input_test_queue(keys.c_str());
                }).detach();
            } else {
                bbgpu_text_input_test_queue(keys.c_str());
            }
            g_test_wait_s = 0;
        }
    }
    static std::string keep;  // the caller copies it at once (runtime_services.c ime_init)
    keep = list;
    if (!keep.empty()) {
        g_box.Offer();
        std::printf("[coop] Party: chalice: the altar's glyph box opens with a list of %zu party glyph(s)\n", rows);
        std::fflush(stdout);
    }
    return keep.empty() ? nullptr : keep.c_str();
}

// The box ended: with the list on, a glyph the party has is welcome (the autopilot may walk the rest); one it does
// not gets a clear notice (the game's own search then answers "not found").
void GlyphClosed(std::uint32_t max_length, const char* text, bool cancelled) {
    if (max_length != glyphs::kGlyphLength) return;
    const bool offered = g_box.Close();
    if (cancelled || !text) return;
    if (!offered || !ListOn()) {
        std::printf("[coop] Party: chalice: glyph box closed with '%s': the pick list was not offered in this box (list %s); left to the game\n",
                    text, ListOn() ? "on" : "off");
        std::fflush(stdout);
        return;
    }
    const std::string typed = text;
    const std::string glyph = glyphs::LowerGlyph(typed);
    bbnet::party::ChannelBoard& board = bbnet::party::FromApi::instance().channels();
    bbnet::party::ChannelBoard::Channel c;
    const char* how = nullptr;
    bool refused = false;
    if (glyphs::ValidGlyph(glyph)) {
        if (board.find_glyph(glyph, &c) && !c.form_data.empty()) {
            how = "on the board";
        } else {
            std::lock_guard<std::mutex> lk(g_list_mu);
            for (const glyphs::Entry& e : g_list) {
                if (e.glyph == glyph && !e.form_on_board && !e.form.empty()) {
                    const std::uint32_t goods = glyphs::GoodsOfForm(e.form);
                    if (g_goods_ready.load(std::memory_order_acquire) && g_goods.count(goods) == 0) {
                        std::printf("[coop] Party: chalice: glyph %s refused at the altar: chalice goods %u is not in the game's data (nothing put on the board)\n",
                                    glyph.c_str(), goods);
                        std::fflush(stdout);
                        refused = true;
                        break;
                    }
                    // A curated glyph: its layout goes on the board before the game's search asks for it.
                    const std::uint64_t id = bbnet::party::ChannelBoard::IdOf(e.form);
                    if (board.known(id) ? board.rename_glyph(id, glyph) : board.adopt(id, e.form, "curated", glyph)) {
                        how = "curated, put on the board";
                    }
                    break;
                }
            }
        }
    }
    if (how) {
        std::printf("[coop] Party: chalice: glyph %s chosen at the altar (%s)\n", glyph.c_str(), how);
        std::fflush(stdout);
        g_altar_auto.store(true, std::memory_order_release);
        return;
    }
    if (refused) {
        party::status::SetAlert("Chalice Glyph\nThis glyph's dungeon cannot be built in this game. Pick another one.");
        return;
    }
    const std::string msg = glyphs::UnknownGlyphText(typed);
    std::printf("[coop] Party: chalice: glyph '%s' chosen at the altar is not in the party's list: %s\n", typed.c_str(), msg.c_str());
    std::fflush(stdout);
    party::status::SetAlert("Chalice Glyph\n" + msg);
}

} // namespace

// A summon message as a guest's game receives it (0x14ba340(SSM, ?, wrapper); wrapper +8 -> message):
// +1 type (1 = invited, 2 = ...), +4/+8 ids, +0x10 the host's map (FrpgNetMan +0xa7c), +0x2c the
// host's ChannelId (FrpgNetMan +0xa88 when the map is in area 29, else 0x8000000000000000; the
// sender 0x14b8625), +0x34 room data size. A ChannelId makes the guest fetch and quick-join it.
BB_COOP_SYSV void SummonMessageProbe(u64, u64, u64 wrapper, u64, u64, u64) {
    std::uint64_t msg = 0;
    if (!wrapper || !SafeGet(wrapper + 8, &msg) || !msg) {
        return;
    }
    std::uint8_t type = 0;
    std::uint32_t map = 0, size = 0;
    std::uint64_t channel = 0;
    SafeGet(msg + 1, &type);
    SafeGet(msg + 0x10, &map);
    SafeGet(msg + 0x2c, &channel);
    SafeGet(msg + 0x34, &size);
    // The room data's head (0x1872360 reads u32 -> GSM +0x16f0, u32 (low byte) -> GSM +0x16f4,
    // then the session descriptor 0xc90dd0): logged for the title join (party_b2 TitleJoin).
    std::uint8_t head[24] = {};
    char hex[sizeof head * 2 + 1] = {};
    if (size >= sizeof head && SafeRead(msg + 0x38, head, sizeof head)) {
        for (std::size_t i = 0; i < sizeof head; ++i) {
            std::snprintf(hex + i * 2, 3, "%02x", head[i]);
        }
    }
    std::printf("[coop] Party: chalice: summon message type %u, host map 0x%08x, ChannelId 0x%llx, room data %u bytes (head %s)\n",
                type, map, static_cast<unsigned long long>(channel), size, hex);
    // A summon into a dungeon: the handler takes the ChannelId only with FrpgNetMan +0xb14 bit 0
    // (the chalice wait, SpEffect 9900). Without it the quick join is skipped and the guest loads
    // m29 without the dungeon (an empty world), so the bit is set for this message (any summon path).
    std::uint64_t net = 0;
    std::uint8_t wait = 0;
    const std::uint64_t at = Guest(0x553b120);
    if (type == 1 && ((map >> 24) & 0xff) == 29 && channel != 0 && !(channel >> 63) && at && SafeGet(at, &net) && net &&
        SafeGet(net + 0xb14, &wait) && !(wait & 1)) {
        const std::uint8_t set = static_cast<std::uint8_t>(wait | 1);
        SafeWrite(net + 0xb14, &set, 1);
        std::printf("[coop] Party: chalice: chalice wait bit (FrpgNetMan +0xb14 bit 0) was clear: set for this summon's quick join\n");
    }
    std::fflush(stdout);
}

namespace {
constexpr std::uint32_t kRecordBits = 1376; // +992 name 0x30 bytes ends here
constexpr std::uint64_t kMapLoadSlotCall = coop::sites::kChaliceTheMapLoadReadsTheQuickJoinedSlot.off; // e8 11 76 aa ff -> 0x13cfd80 (9020, 7)
std::atomic<double> g_quick_join_at{0};
std::atomic<int> g_quick_join_slot{-1};      // the helper slot the quick join wrote (slot 0)
std::atomic<std::uint64_t> g_carried{0};     // the host's dungeon carried into load mode 1
void* g_set_load_mode = nullptr;
// The host's dungeon record a quick join carried into load mode 1 (what a guest brings home), 0.7.6.
SlotRecord g_carried_rec;
std::atomic<bool> g_carried_rec_valid{false};

using FlagGet = std::uint32_t(BB_COOP_SYSV*)(u64, std::uint32_t, std::uint32_t);
using FlagSet = void(BB_COOP_SYSV*)(u64, std::uint32_t, std::uint32_t, std::uint32_t);

std::uint32_t RecordBase(int slot) {
    return kRecordBase + static_cast<std::uint32_t>(slot) * kRecordStride;
}

// The slot a quick join wrote, within the last 180 s or while its dungeon is carried in load mode 1
// (the loads that follow in the host's world), while its record holds a dungeon map (area 29); -1
// otherwise.
int JoinedSlot(u64 man) {
    const int slot = g_quick_join_slot.load();
    const double joined = g_quick_join_at.load();
    const bool armed = joined > 0 && Seconds() - joined < 180;
    if (!man || slot < 0 || slot >= kSlots || (!armed && !g_carried.load())) {
        return -1;
    }
    const std::uint32_t map = reinterpret_cast<FlagGet>(Guest(0x13cfd80))(man, RecordBase(slot) + 96, 32);
    return (map & 0xff000000u) == 0x1d000000u ? slot : -1;
}
} // namespace

// The ritual helper's steps around a summoned member's quick join (step table 0x1aaa8c0):
// request 6 (0x1aa5280) -> STEP_Exec_forQuickJoin 0x1aa81d0 (the fetched channel -> the helper's
// slot record), request 7 -> STEP_Exec_forCancel 0x1aa8410 (the slot record reset to empty).
namespace {
void LogHelperStep(const char* what, u64 helper) {
    std::uint32_t slot = 0xffffffffu, state = 0, busy = 0;
    std::uint64_t ch = 0, id = 0;
    SafeGet(helper + 0xc8, &slot);
    SafeGet(helper + 0xd0, &ch);
    SafeGet(helper + 0x25c, &state);
    SafeGet(helper + 0x264, &busy);
    if (ch) SafeGet(ch + 0x10, &id);
    std::uint32_t bits = 0;
    ReadEventFlagValue(9020, 7, &bits);
    std::printf("[coop] Party: chalice: helper %s: slot %u (current slots 0x%x), state %u, busy %u, channel object %s (id 0x%llx)\n",
                what, slot, bits, state, busy, ch ? "set" : "none", static_cast<unsigned long long>(id));
    std::fflush(stdout);
}
} // namespace

BB_COOP_SYSV void QuickJoinRequestProbe(u64 helper, u64 channel_at, u64, u64, u64, u64) {
    std::uint64_t want = 0, net = 0;
    std::uint8_t on = 0, b9f6 = 0, b9f8 = 0, ba50 = 0;
    SafeGet(channel_at, &want);
    const std::uint64_t at = Guest(0x553b120);
    if (at && SafeGet(at, &net) && net) {
        SafeGet(net + 8, &on);
        SafeGet(net + 0x9f6, &b9f6);
        SafeGet(net + 0x9f8, &b9f8);
        SafeGet(net + 0xa50, &ba50);
    }
    std::printf("[coop] Party: chalice: quick join request for 0x%llx (net online %u, 9f6 %u, 9f8 %u, a50 %u)\n",
                static_cast<unsigned long long>(want), on, b9f6, b9f8, ba50);
    LogHelperStep("quick join request", helper);
}

BB_COOP_SYSV void QuickJoinStepProbe(u64 helper, u64, u64, u64, u64, u64) {
    std::uint32_t slot = 0xffffffffu;
    SafeGet(helper + 0xc8, &slot);
    g_quick_join_slot.store(slot < static_cast<std::uint32_t>(kSlots) ? static_cast<int>(slot) : -1);
    g_quick_join_at.store(Seconds());
    LogHelperStep("STEP_Exec_forQuickJoin", helper);
}

BB_COOP_SYSV void CancelStepProbe(u64 helper, u64, u64, u64, u64, u64) {
    LogHelperStep("STEP_Exec_forCancel", helper);
}

// ---- 0.7.6: the dungeon and its progress come home with the guest (docs/party/chalice.md 9) ----
// A guest played the host's dungeon in the host's world (load mode 1: the overlay holds the host's
// flags, the guest's lamps / shortcuts there included). Back in its own world (load mode 0) the
// dungeon goes into a free altar slot 1..6 of the guest's own flag store and the lamps / shortcuts
// the party reached are set in that slot's groups (area 40 + slot ids). A dungeon the guest already
// has only gets the progress (OR, nothing is ever cleared); a slot holding a dungeon is never
// overwritten. Gated by the host's "Shared lamps" rule (party::status::ShareLamps); no toggle of its own.
namespace {
const std::vector<std::uint32_t>& ProgressIdList() {
    static const std::vector<std::uint32_t> ids = [] {
        std::vector<IdRange> ranges;
        for (const progress::CategoryRange& r : progress::CategoryRanges()) {
            if (r.cat == progress::Category::lamp_unlocked || r.cat == progress::Category::shortcut_door ||
                r.cat == progress::Category::boss_defeated) {
                ranges.push_back({r.first, r.last});
            }
        }
        return ProgressIds(ranges);
    }();
    return ids;
}

std::vector<std::uint32_t> ReadReached(u64 man) {
    std::vector<std::uint32_t> out;
    const FlagGet get = reinterpret_cast<FlagGet>(Guest(0x13cfd80));
    for (std::uint32_t id : ProgressIdList()) {
        if (get(man, id, 1)) out.push_back(id);
    }
    ExpandLamps(&out);
    return out;
}

void BringDungeonHome(u64 man, const SlotRecord& brought, const std::vector<std::uint32_t>& reached) {
    if (!party::status::ShareLamps()) {
        std::printf("[coop] Party: chalice: progress home: Shared lamps is off, the host's dungeon stays the host's\n");
        std::fflush(stdout);
        return;
    }
    const FlagGet get = reinterpret_cast<FlagGet>(Guest(0x13cfd80));
    const FlagSet set = reinterpret_cast<FlagSet>(Guest(0x13d0060));
    using SetOne = void(BB_COOP_SYSV*)(u64, std::uint32_t, std::uint32_t);
    const SetOne set_one = reinterpret_cast<SetOne>(Guest(0x13cfcc0));
    std::array<SlotRecord, 7> own;
    for (int k = 0; k < kSlots; ++k) {
        for (int i = 0; i < kRecordDwords; ++i) {
            own[static_cast<std::size_t>(k)].w[static_cast<std::size_t>(i)] = get(man, RecordBase(k) + 32u * static_cast<std::uint32_t>(i), 32);
        }
    }
    const MergePlan plan = PlanMerge(own, brought);
    const unsigned long long ch = RecordChannel(brought);
    if (plan.kind == MergeKind::None) {
        std::printf("[coop] Party: chalice: progress home: dungeon %llu not added (%s)\n", ch, plan.why);
        std::fflush(stdout);
        return;
    }
    if (plan.kind == MergeKind::Added) {
        for (int i = 0; i < kRecordDwords; ++i) {
            set(man, RecordBase(plan.slot) + 32u * static_cast<std::uint32_t>(i), 32, brought.w[static_cast<std::size_t>(i)]);
        }
    }
    int newly = 0;
    for (std::uint32_t id : reached) {
        const std::uint32_t dst = SlotFlagId(id, plan.slot);
        if (dst && !get(man, dst, 1)) {
            set_one(man, dst, 1);
            ++newly;
        }
    }
    std::string ids;
    for (std::size_t i = 0; i < reached.size() && i < 12; ++i) ids += (i ? "," : "") + std::to_string(reached[i]);
    std::printf("[coop] Party: chalice: progress home: reached in the host's world: %s%s\n", ids.c_str(),
                reached.size() > 12 ? ",..." : "");
    std::uint32_t check = 0;
    for (int i = 1; i < 3; ++i) check |= get(man, RecordBase(plan.slot) + 32u * static_cast<std::uint32_t>(i), 32);
    std::printf("[coop] Party: chalice: progress home: dungeon %llu %s slot %d, %d of %zu lamp / shortcut flags set "
                "(record reads back 0x%x)\n",
                ch, plan.kind == MergeKind::Added ? "added to the altar in" : "already in", plan.slot, newly, reached.size(), check);
    std::fflush(stdout);
}
} // namespace

// A summoned member's game quick-joins the host's dungeon into its slot record (0x1aa81d0), then
// the session load switches its event flags to load mode 1 (SetLoadMode 0x13bb590: the flag groups
// move onto other storage, only the slot bit 9020+k is carried over). The map load (0x1928680) then
// reads the slot record's dungeon map (+96) from that storage, finds none and loads m255 (live: the
// guest fell through an empty world). So the record is carried over too: snapshotted before the
// switch, written into the load-mode-1 storage after it — transient, never the member's save.
//
// The quick join always writes slot 0's record (the network slot), but the map load reads the
// record of the CURRENT slot (9020+k). A member whose own ritual dungeon is selected (slot 1..)
// loaded m255 (live: "slot 1's record holds no dungeon", the guest sent home 3 s later). So the
// map load's slot read answers the quick-joined slot (MapLoadSlotBits), also for the loads that
// follow in the host's world (load mode 1 with the dungeon carried). The slot records are not part
// of the load-mode-1 storage: a record written under the current slot there reached the member's
// save (live: its own slot-1 dungeon replaced by the host's after a summoned save), so only the
// quick-joined slot's own record is written.

// 0.7.6 (chaliceechoes): a B2 re-join of a guest that already stands in the host's dungeon (the respawn
// after a wipe in it, a lamp warp between its lamps) goes through the flag snapshot's K11 step, which sets
// load mode 0 and later mode 1 again. That is not a trip home: the carried dungeon survives it
// (KeepDungeonCarry), and the next mode-1 carry re-writes the cached record, else the load read the
// guest's own slot and built another dungeon (smoke clw: the own Hintertomb layout under the host's).
namespace {
std::atomic<double> g_keep_at{0};            // KeepDungeonCarry(): when; 0 none
std::uint32_t g_rec_cache[kRecordBits / 32]; // the last carried record (game thread only)
int g_rec_from = -1;
bool KeepActive() {
    const double at = g_keep_at.load();
    return at > 0 && Seconds() - at < 60.0 && g_carried.load() != 0 && g_rec_from >= 0;
}
} // namespace

void KeepDungeonCarry() {
    if (g_carried.load() != 0 && g_rec_from >= 0) {
        g_keep_at.store(Seconds());
    }
}

// 0.7.7 (chalshop077): the event flag tree's nodes for the type-9 blocks of area 29 (92900..92909: the dungeon's sub-feature
// "case" flags 92905300 + n, read INLINE by the EMEVD events that enable the dungeon's Bath Messengers, baths, special
// characters ...; the EMEVD does not go through IsEventFlag / GetEventFlagValue) point at the group of the CURRENT slot
// (the remap 0x13b89b0, run by the last own-world load, and not run again by the load mode 1 switch). A summoned member
// whose own ritual dungeon is the current slot (1..) read ITS OWN dungeon's features in the host's dungeon: the Bath
// Messengers stayed disabled (player report, Lower Loran layer 3: no shop at all; the member without a dungeon of its own
// reads slot 0, the quick-joined slot, and never saw it). After the switch to load mode 1 the nodes are re-pointed to the
// quick-joined slot's groups (resolve_group_key 0x13bc710 (type 9, area 40 + slot, block 0, zone)); the own-world rebuild
// of the switch back (0x13b6540 + the remap) restores them. Nothing is written to the flags; BB_PARTY_CHALICE_CASETREE=0
// turns it off (tests).
void RepointCaseGroups(u64 man, int slot) {
    static const bool off = std::getenv("BB_PARTY_CHALICE_CASETREE") && std::string(std::getenv("BB_PARTY_CHALICE_CASETREE")) == "0";
    if (off || !man || slot < 0 || slot >= kSlots) {
        return;
    }
    using KeyFn = std::uint32_t(BB_COOP_SYSV*)(int, int, int, int);
    const KeyFn key_of = reinterpret_cast<KeyFn>(Guest(0x13bc710));
    std::uint64_t head = 0;
    if (!SafeGet(man + 0x38, &head) || head < 0x10000) {
        return;
    }
    int moved = 0, same = 0, missing = 0;
    for (std::uint32_t zone = 0; zone < 10; ++zone) {
        const std::uint32_t block = 92900u + zone;
        std::uint64_t node = 0, cand = head;
        if (!SafeGet(head + 8, &node)) {
            return;
        }
        for (int guard = 0; guard < 64; ++guard) {
            std::uint8_t nil = 1;
            if (node < 0x10000 || !SafeGet(node + 0x19, &nil) || nil != 0) {
                break;
            }
            std::uint32_t b = 0;
            if (!SafeGet(node + 0x20, &b)) {
                break;
            }
            std::uint64_t next = 0;
            if (b >= block) {
                cand = node;
                if (!SafeGet(node, &next)) break;
            } else if (!SafeGet(node + 0x10, &next)) {
                break;
            }
            node = next;
        }
        std::uint32_t cb = 0;
        if (cand == head || !SafeGet(cand + 0x20, &cb) || cb != block) {
            ++missing;
            continue;
        }
        const std::uint32_t key = key_of(9, 40 + slot, 0, static_cast<int>(zone));
        std::int32_t kind = 0;
        std::uint64_t at = 0;
        if (!SafeGet(cand + 0x28, &kind) || !SafeGet(cand + 0x30, &at)) {
            ++missing;
            continue;
        }
        if (kind == 1 && at == key) {
            ++same;
            continue;
        }
        const std::int32_t one = 1;
        const std::uint64_t k64 = key;
        SafeWrite(cand + 0x28, &one, sizeof one);
        SafeWrite(cand + 0x30, &k64, sizeof k64);
        ++moved;
    }
    std::printf("[coop] Party: chalice: load mode 1: the area 29 type-9 flag groups (92900..92909) read the quick-joined slot %d's data "
                "(%d re-pointed, %d already, %d not found)\n", slot, moved, same, missing);
    std::fflush(stdout);
}

BB_COOP_SYSV void SetLoadModeHook(u64 man, u64 mode) {
    using Fn = void(BB_COOP_SYSV*)(u64, u64);
    std::int32_t cur = -1;
    const double joined = g_quick_join_at.load();
    const bool keep = KeepActive();
    const bool carry = static_cast<std::uint32_t>(mode) == 1 && man && SafeGet(man + kLoadModeOff, &cur) && cur == 0 &&
                       ((joined > 0 && Seconds() - joined < 180) || keep);
    std::uint32_t rec[kRecordBits / 32] = {};
    int slot = -1, from = -1;
    if (carry) {
        const FlagGet get = reinterpret_cast<FlagGet>(Guest(0x13cfd80));
        slot = SlotFromBits(get(man, kSlotFlag, kSlots));
        if (keep) {
            from = g_rec_from;
            std::memcpy(rec, g_rec_cache, sizeof rec);
        } else {
            from = JoinedSlot(man);
            if (from < 0) from = slot;
            if (from >= 0) {
                for (std::uint32_t i = 0; i < kRecordBits / 32; ++i) rec[i] = get(man, RecordBase(from) + 32 * i, 32);
            }
        }
    }
    // 0.7.6: a guest leaving the host's world with the host's dungeon carried takes its progress home.
    std::vector<std::uint32_t> reached;
    SlotRecord brought;
    bool bring = false;
    if (static_cast<std::uint32_t>(mode) == 0 && man && SafeGet(man + kLoadModeOff, &cur) && cur == 1 &&
        g_carried_rec_valid.exchange(false)) {
        brought = g_carried_rec;
        bring = true;
        reached = ReadReached(man);
    }
    if (static_cast<std::uint32_t>(mode) == 0) {
        if (keep) {
            std::printf("[coop] Party: chalice: load mode 0 inside a re-join in the host's dungeon: its dungeon stays carried\n");
            std::fflush(stdout);
        } else {
            // An own-world load: a quick join that never reached load mode 1 (a failed join) no longer
            // redirects the map load (the member's own dungeon within the 180 s would load the host's).
            if (joined > 0 && JoinedSlot(man) >= 0) {
                std::printf("[coop] Party: chalice: load mode 0: the quick join of %.0f s ago never loaded; its slot no longer read\n",
                            Seconds() - joined);
                std::fflush(stdout);
            }
            g_quick_join_at.store(0);
            g_carried.store(0);
            g_keep_at.store(0);
        }
    }
    reinterpret_cast<Fn>(g_set_load_mode)(man, mode);
    if (bring) {
        BringDungeonHome(man, brought, reached);
    }
    if (!carry || from < 0) {
        return;
    }
    g_quick_join_at.store(0);
    g_keep_at.store(0);
    if ((rec[3] & 0xff000000u) != 0x1d000000u) {
        std::printf("[coop] Party: chalice: load mode 1: slot %d's record holds no dungeon (map 0x%08x): not carried\n", from, rec[3]);
        std::fflush(stdout);
        return;
    }
    const FlagGet get = reinterpret_cast<FlagGet>(Guest(0x13cfd80));
    const FlagSet set = reinterpret_cast<FlagSet>(Guest(0x13d0060));
    const std::uint32_t before = get(man, RecordBase(from) + 96, 32);
    for (std::uint32_t i = 0; i < kRecordBits / 32; ++i) set(man, RecordBase(from) + 32 * i, 32, rec[i]);
    const std::uint32_t after = get(man, RecordBase(from) + 96, 32);
    const std::uint64_t channel = ChannelFromDwords(rec[1], rec[2]);
    g_carried.store(channel);
    for (int i = 0; i < kRecordDwords; ++i) g_carried_rec.w[static_cast<std::size_t>(i)] = rec[i];
    g_carried_rec_valid.store(true);
    std::memcpy(g_rec_cache, rec, sizeof rec);
    g_rec_from = from;
    std::printf("[coop] Party: chalice: load mode 1: slot %d's record (dungeon %llu, map 0x%08x) carried over%s%s (map read 0x%08x -> 0x%08x)\n",
                from, static_cast<unsigned long long>(channel), rec[3], keep ? " again (a re-join inside the dungeon)" : "",
                slot >= 0 && slot != from ? (", the map loads read it, not the current slot " + std::to_string(slot) + "'s").c_str() : "",
                before, after);
    std::fflush(stdout);
    if (static_cast<std::uint32_t>(mode) == 1) {
        RepointCaseGroups(man, from);
    }
}

// The map load's read of the current slot (GetEventFlagValue(9020, 7) at 0x192876a, only for an
// area-29 map): the quick-joined slot while its record holds the host's dungeon.
BB_COOP_SYSV std::uint32_t MapLoadSlotBits(u64 man, std::uint32_t flag, std::uint32_t bits) {
    const std::uint32_t own = reinterpret_cast<FlagGet>(Guest(0x13cfd80))(man, flag, bits);
    const int joined = flag == kSlotFlag && bits == static_cast<std::uint32_t>(kSlots) ? JoinedSlot(man) : -1;
    if (joined < 0 || SlotFromBits(own) == joined) {
        return own;
    }
    std::printf("[coop] Party: chalice: map load: the quick-joined slot %d's dungeon, not the current slot %d's\n", joined,
                SlotFromBits(own));
    std::fflush(stdout);
    return InDungeonSlotBits(own, joined);
}

// The game's other reads of "the dungeon I am in" (GetEventFlagValue(9020, 7), only in area 29):
// the in-game step 0x193ac10 sets FrpgNetMan +0xa88 (the ChannelId signs, messages and summon
// messages carry) from the current slot's record every frame (call 0x1941b05), and the map load
// step 0x1937570 sets FrpgNetMan +0xb14 bit 1 from the current slot's channel object (0x1937e7b).
// A summoned member whose own ritual dungeon is selected (slot 1..) stood in the host's dungeon
// with its own dungeon's ChannelId there: its signs and messages went to its own dungeon. While the
// host's dungeon is carried (load mode 1, the quick-joined slot) these reads answer that slot; the
// event flags themselves are never changed, and a load mode 0 load (home) ends it, so +0xa88 is
// the member's own dungeon again on the next frame there. Logged once per change.
namespace {
constexpr std::uint64_t kNetChannelSlotCall = coop::sites::kChaliceTheInGameChannelIdFrpgNetMan0xa88ReadsThe.off;  // 0x193ac10: -> FrpgNetMan +0xa88
constexpr std::uint64_t kNetChannelObjCall = coop::sites::kChaliceTheMapLoadSChannelObjectFrpgNetMan0xb14Re.off;   // 0x1937570: -> FrpgNetMan +0xb14 bit 1
std::atomic<int> g_in_dungeon_logged{-2};
} // namespace

BB_COOP_SYSV std::uint32_t InDungeonSlotHook(u64 man, std::uint32_t flag, std::uint32_t bits) {
    const std::uint32_t own = reinterpret_cast<FlagGet>(Guest(0x13cfd80))(man, flag, bits);
    const int joined = flag == kSlotFlag && bits == static_cast<std::uint32_t>(kSlots) ? JoinedSlot(man) : -1;
    const std::uint32_t out = InDungeonSlotBits(own, joined);
    const int key = out != own ? joined : -1;
    if (g_in_dungeon_logged.exchange(key) != key) {
        if (key >= 0) {
            std::printf("[coop] Party: chalice: in the host's dungeon: the game's current dungeon (FrpgNetMan +0xa88) is the "
                        "quick-joined slot %d's (dungeon %llu), not the own slot %d's\n",
                        joined, static_cast<unsigned long long>(g_carried.load()), SlotFromBits(own));
        } else {
            std::printf("[coop] Party: chalice: the game's current dungeon is the own current slot %d's\n", SlotFromBits(own));
        }
        std::fflush(stdout);
    }
    return out;
}

// 0.7.6 (chaliceshop): the dungeon's type-9 flags (ids 9 29 b zzz nnn = 92900000..92999999: the feature "case" flags
// 92905300 + DungeonFeatureParam.eventflagId, which the EMEVD boss lots and the Bath Messenger's Sinister Root Chalice
// rows 92905385-92905389 test) are not in the load-mode-1 overlay: they live in the member's own pool, in the group of
// the CURRENT slot (the remap 0x13b89b0 reads 9020..9026). The quick join writes the host's dungeon's flags into the
// quick-joined slot's group (slot 0), so a member whose own ritual dungeon is the current slot (1..) read ITS OWN dungeon's
// features there: the host sold the Sinister Lower Pthumeru Root Chalice (feature 85, a Lower Pthumeru Chalice dungeon) and
// the guest's Bath Messenger did not list it (player report 2026-10-25). While the host's dungeon is carried the reads of
// those ids are redirected to the quick-joined slot's group (area 40 + slot, same block / zone / index). Nothing is
// written; BB_PARTY_CHALICE_CASEFLAGS=0 turns it off (tests).
namespace {
using IsFlagOrig = std::uint8_t(BB_COOP_SYSV*)(u64, std::uint32_t, std::uint8_t*);
void* g_orig_is_flag = nullptr;
void* g_orig_get_value = nullptr;
std::atomic<int> g_case_logged{-2};

std::uint32_t CaseFlagRedirect(u64 man, std::uint32_t id) {
    static const bool off = std::getenv("BB_PARTY_CHALICE_CASEFLAGS") && std::string(std::getenv("BB_PARTY_CHALICE_CASEFLAGS")) == "0";
    if (off || id < 92900000u || id > 92999999u) {
        return id;
    }
    // JoinedSlot: the slot a quick join wrote within the last 180 s (the map load itself and the EMEVD init events
    // run in load mode 0) or while its dungeon is carried in load mode 1.
    const int slot = JoinedSlot(man);
    if (slot < 0) {
        return id;
    }
    if (g_case_logged.exchange(slot) != slot) {
        std::printf("[coop] Party: chalice: the dungeon's feature flags (type 9, 92900000..92999999) are read from the quick-joined "
                    "slot %d's group (the host's dungeon), not the current slot's\n", slot);
        std::fflush(stdout);
    }
    return 94000000u + static_cast<std::uint32_t>(slot) * kRecordStride + (id - 92900000u);
}

BB_COOP_SYSV std::uint8_t IsFlagHook(u64 man, std::uint32_t id, std::uint8_t* exists) {
    return reinterpret_cast<IsFlagOrig>(g_orig_is_flag)(man, CaseFlagRedirect(man, id), exists);
}

BB_COOP_SYSV std::uint32_t GetValueHook(u64 man, std::uint32_t id, std::uint32_t bits) {
    return reinterpret_cast<FlagGet>(g_orig_get_value)(man, CaseFlagRedirect(man, id), bits);
}
} // namespace

void InstallEsdCount();  // defined below (the Ritual Altar's inventory test, community glyph list)

void InstallProbes() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    BbGameMenu::SetTextOverride(&AltarText);
    BbGameMenu::SetImePreset(&PartyGlyph);
    BbGameMenu::SetImeChoices(&GlyphChoices);
    BbGameMenu::SetImeClosed(&GlyphClosed);
    InstallEsdCount();
    HookPrologue(coop::sites::kChaliceSummonMessageProbe, &SummonMessageProbe);
    HookPrologue(coop::sites::kChaliceQuickJoinRequestProbe, &QuickJoinRequestProbe);
    HookPrologue(coop::sites::kChaliceQuickJoinStepProbe, &QuickJoinStepProbe);
    HookPrologue(coop::sites::kChaliceCancelStepProbe, &CancelStepProbe);
    ReplacePrologue(coop::sites::kChaliceCarryTheSlotRecordIntoLoadMode1, reinterpret_cast<const void*>(&SetLoadModeHook), &g_set_load_mode);
    HookCallSite(coop::sites::kChaliceTheMapLoadReadsTheQuickJoinedSlot, reinterpret_cast<const void*>(&MapLoadSlotBits));
    HookCallSite(coop::sites::kChaliceTheInGameChannelIdFrpgNetMan0xa88ReadsThe, reinterpret_cast<const void*>(&InDungeonSlotHook));
    HookCallSite(coop::sites::kChaliceTheMapLoadSChannelObjectFrpgNetMan0xb14Re, reinterpret_cast<const void*>(&InDungeonSlotHook));
    ReplacePrologue(coop::sites::kChaliceTheDungeonSFeatureFlagsIsEventFlagReadThe, reinterpret_cast<const void*>(&IsFlagHook), &g_orig_is_flag);
    ReplacePrologue(coop::sites::kChaliceTheDungeonSFeatureFlagsGetEventFlagValueR, reinterpret_cast<const void*>(&GetValueHook), &g_orig_get_value);
}

namespace {

// SprjHolygrail (0x553e9e8) +8 -> obj[7] (SprjDungeonGateIns); +0x108 its CSDungeonRitualHelper:
// +0xc8 slot, +0xd0 channel object (= obj +0x1d8, what the map load reads), +0xd8 ChannelId,
// +0xe0 u32, +0xe8 chalice goods id, +0xf8 18 u32 layout, +0x140 16-byte online id (0x1a9c490).
std::uint64_t HelperOf(int slot) {
    std::uint64_t grail = 0, arr = 0, obj = 0;
    const std::uint64_t at = Guest(0x553e9e8);
    if (slot < 0 || slot >= kSlots || !at || !SafeGet(at, &grail) || grail < 0x10000 ||
        !SafeGet(grail + 8, &arr) || arr < 0x10000 || !SafeGet(arr + 8 * slot, &obj) || obj < 0x10000) {
        return 0;
    }
    return obj + 0x108;
}

bool HelperFields(int slot, std::uint32_t out[0x1e]) {
    const std::uint64_t h = HelperOf(slot);
    if (!h) return false;
    // FormData v4 words: {4, 0x7c, +0xe0, +0xe8, +0xf8 x18, +0x140 x4}
    out[0] = 4;
    out[1] = 0x7c;
    bool ok = SafeGet(h + 0xe0, &out[2]) && SafeGet(h + 0xe8, &out[3]);
    for (int i = 0; ok && i < 18; ++i) ok = SafeGet(h + 0xf8 + 4 * i, &out[4 + i]);
    for (int i = 0; ok && i < 4; ++i) ok = SafeGet(h + 0x140 + 4 * i, &out[22 + i]);
    return ok;
}

std::string HelperDump(int slot) {
    const std::uint64_t h = HelperOf(slot);
    if (!h) return "-";
    std::uint64_t ch_obj = 0, id = 0;
    std::uint32_t hs = 0, mode = 0;
    SafeGet(h + 0xc8, &hs);
    SafeGet(h + 0xd0, &ch_obj);
    SafeGet(h + 0xd8, &id);
    SafeGet(h - 0x108 + 0x364, &mode);
    std::string s = "slot " + std::to_string(hs) + ", gate mode " + std::to_string(mode) + ", channel object " +
                    (ch_obj ? "set" : "none") + ", id " + std::to_string(id) + ", fields";
    std::uint32_t w[0x1e] = {};
    if (HelperFields(slot, w)) {
        char b[16];
        for (int i = 2; i < 26; ++i) {
            std::snprintf(b, sizeof b, " %x", w[i]);
            s += b;
        }
    }
    return s;
}

} // namespace

std::vector<std::uint8_t> SlotFormData(int slot) {
    // The live helper first (what the game itself would upload, 0x1a9a8f0), else the slot record.
    {
        std::uint32_t w[0x1f] = {};
        if (HelperFields(slot, w) && w[3] != 0) {
            std::vector<std::uint8_t> out(0x7c);
            std::memcpy(out.data(), w, 0x7c);
            return out;
        }
    }
    std::vector<std::uint8_t> out;
    if (slot < 0 || slot >= kSlots) {
        return out;
    }
    const std::uint32_t base = kRecordBase + static_cast<std::uint32_t>(slot) * kRecordStride;
    std::vector<std::uint32_t> words = {4, 0x7c};
    auto get = [&](std::uint32_t bit) {
        std::uint32_t v = 0;
        if (!ReadEventFlagValue(base + bit, 32, &v)) {
            words.clear();
        }
        return v;
    };
    std::uint32_t e0 = get(96), e8 = get(128);
    if (words.empty()) {
        return out;
    }
    words.push_back(e0);
    words.push_back(e8);
    for (int i = 0; i < 18 && !words.empty(); ++i) {
        const std::uint32_t v = get(160 + 32 * i);
        if (!words.empty()) words.push_back(v);
    }
    for (int i = 0; i < 4 && !words.empty(); ++i) {
        const std::uint32_t v = get(736 + 32 * i);
        if (!words.empty()) words.push_back(v);
    }
    if (words.empty()) {
        return out;
    }
    while (words.size() < 0x7c / 4) {
        words.push_back(0);
    }
    out.resize(0x7c);
    std::memcpy(out.data(), words.data(), 0x7c);
    return out;
}

std::uint64_t RawNetChannel();

State Read() {
    State s;
    std::uint64_t man = 0;
    const std::uint64_t slot_at = Guest(kEventFlagManSlot);
    if (!slot_at || !SafeGet(slot_at, &man) || man < 0x10000) {
        return s;
    }
    std::int32_t mode = -1;
    if (SafeGet(man + kLoadModeOff, &mode)) {
        s.load_mode = mode;
    }
    std::uint32_t bits = 0;
    if (!ReadEventFlagValue(kSlotFlag, kSlots, &bits)) {
        return s;
    }
    s.valid = true;
    s.slot = SlotFromBits(bits);
    if (s.slot >= 0) {
        const std::uint32_t base = kRecordBase + static_cast<std::uint32_t>(s.slot) * kRecordStride;
        std::uint32_t lo = 0, hi = 0x80000000u;
        if (ReadEventFlagValue(base + kChannelLoBit, 32, &lo) && ReadEventFlagValue(base + kChannelHiBit, 32, &hi)) {
            s.channel = ChannelFromDwords(lo, hi);
        }
    }
    return s;
}

namespace {

// The dungeons in the local game's 7 slots that hold a map: {slot, ChannelId the board can hold}.
std::vector<std::pair<int, std::uint64_t>> OwnDungeons() {
    std::vector<std::pair<int, std::uint64_t>> out;
    for (int k = 0; k < kSlots; ++k) {
        const std::uint32_t base = kRecordBase + static_cast<std::uint32_t>(k) * kRecordStride;
        std::uint32_t map = 0, lo = 0, hi = 0x80000000u;
        if (ReadEventFlagValue(base + 96, 32, &map) && (map & 0xff000000u) == 0x1d000000u &&
            ReadEventFlagValue(base + kChannelLoBit, 32, &lo) && ReadEventFlagValue(base + kChannelHiBit, 32, &hi)) {
            const std::uint64_t id = ChannelFromDwords(lo, hi);
            if (BoardChannel(id)) out.push_back({k, id});
            continue;
        }
        // Summoned / title-joined (load mode 1) the flag store holds the host's world; the slot's ritual helper object
        // keeps the member's own dungeon (its ChannelId at +0xd8, the layout fields SlotFormData reads).
        std::uint32_t w[0x1e] = {};
        std::uint64_t id = 0;
        const std::uint64_t h = HelperOf(k);
        if (h && SafeGet(h + 0xd8, &id) && BoardChannel(id) && HelperFields(k, w) && w[3] != 0) out.push_back({k, id});
    }
    return out;
}

std::string name_for_list() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_host_name.empty() ? "host" : g_host_name;
}

// Host: the pick list. Every 3 s while the setting is on: the host's own dungeons (all 7 slots) go on the board with
// their FormData, then the list is built from the board and the curated file.
void HostGlyphList(const State& s, const std::string& me) {
    static double next = 0;
    const double now = Seconds();
    if (now < next) return;
    next = now + 3.0;
    if (DbOn()) LoadDb();
    if (!ListOn()) {
        std::lock_guard<std::mutex> lk(g_list_mu);
        if (!g_list.empty()) {
            g_list.clear();
            g_list_choices.clear();
        }
        g_list_text.store(false, std::memory_order_release);
        return;
    }
    LoadCurated();
    bbnet::party::ChannelBoard& board = bbnet::party::FromApi::instance().channels();
    if (s.load_mode == 0) {  // the slots are the host's own only in its own world
        for (const auto& [slot, id] : OwnDungeons()) {
            const std::vector<std::uint8_t> fd = SlotFormData(slot);
            if (fd.empty()) continue;
            const std::string b64 = bbnet::party::b64_encode(fd.data(), fd.size());
            if (!board.known(id)) {
                board.adopt(id, b64, me);
            } else if (board.form_data(id).empty()) {
                board.set_form_data(id, b64);
            }
        }
    }
    std::vector<glyphs::BoardItem> items;
    for (const bbnet::party::ChannelBoard::Channel& c : board.channels()) {
        glyphs::BoardItem b;
        b.glyph = c.glyph;
        b.owner = c.owner;
        b.goods = glyphs::GoodsOfForm(c.form_data);
        b.depth = static_cast<int>(c.ritual_level);
        b.has_form = !c.form_data.empty();
        b.touched = c.touched;
        items.push_back(std::move(b));
    }
    std::vector<glyphs::Entry> community;
    if (DbOn()) {
        LoadGoods();
        std::lock_guard<std::mutex> lk(g_list_mu);
        if (g_goods_ready.load(std::memory_order_acquire)) {  // rows wait for the game's params: they are checked against them
            std::vector<std::string> dropped;
            community = glyphdb::ToRows(
                g_db, [](const std::uint8_t* d, std::size_t n) { return bbnet::party::b64_encode(d, n); },
                [](std::uint32_t goods) { return g_goods.count(goods) != 0; }, &dropped);
            static std::set<std::string> logged;
            for (const std::string& g : dropped) {
                if (logged.insert(g).second) {
                    std::printf("[coop] Party: chalice: community glyph %s dropped: its chalice goods id is not in the game's data\n", g.c_str());
                }
            }
        }
    }
    std::vector<glyphs::Entry> list = glyphs::BuildList(me, std::move(items), g_curated, community);
    const std::string choices = glyphs::EncodeChoices(list);
    std::lock_guard<std::mutex> lk(g_list_mu);
    if (choices != g_list_choices) {
        g_list = std::move(list);
        g_list_choices = choices;
        std::printf("[coop] Party: chalice: glyph list: %zu glyph(s)\n", g_list.size());
        int community = 0;  // the community rows: the first three only (the list can hold 200)
        for (const glyphs::Entry& e : g_list) {
            if (e.source == "glyphdb" && ++community > 3) continue;
            std::printf("[coop] Party: chalice: glyph list: %s [%s] %s\n", e.glyph.c_str(), e.source.c_str(), e.label.c_str());
        }
        std::fflush(stdout);
    }
    if (g_list.empty() == g_list_text.load()) {
        g_list_text.store(!g_list.empty(), std::memory_order_release);
        if (!g_list.empty() && !g_party_dungeon.load()) {
            const bool solo_db = DbOn() && !BbSettings::Get().party_glyph_list.load();
            CopyU16(g_party_label, sizeof g_party_label / sizeof g_party_label[0], solo_db ? "Pick a Chalice Glyph" : "Enter a party glyph");
            CopyU16(g_party_help, sizeof g_party_help / sizeof g_party_help[0],
                    solo_db ? "Pick a Chalice Glyph from the community list (Noxde's), or type a code."
                            : "Pick one of the party's Chalice Glyphs from a list, or type a code.");
        }
    }
}

// Guest: every dungeon in its 7 slots (not the host's joined one) for the host's pick list, each at most every 60 s.
void GuestSlotForms(const State& s, double now) {
    static std::map<std::uint64_t, double> sent;
    static double next = 0;
    if (now < next) return;
    next = now + 5.0;
    if (s.load_mode != 0 && s.load_mode != 1) return;
    for (const auto& [slot, id] : OwnDungeons()) {
        if (slot == 0 && s.load_mode == 1) continue;  // the quick-joined host dungeon
        if (slot == s.slot) continue;                 // the current slot goes with the old per-dungeon message
        auto it = sent.find(id);
        if (it != sent.end() && now - it->second < 60.0) continue;
        const std::vector<std::uint8_t> fd = SlotFormData(slot);
        if (fd.empty()) continue;
        const std::string b64 = bbnet::party::b64_encode(fd.data(), fd.size());
        std::lock_guard<std::mutex> lk(g_mu);
        g_form_queue.push_back("{\"id\":\"" + std::to_string(id) + "\",\"form\":\"" + b64 + "\",\"cur\":0}");
        while (g_form_queue.size() > 16) g_form_queue.pop_front();
        if (it == sent.end()) {
            std::printf("[coop] Party: chalice: dungeon %llu of slot %d: FormData for the host's glyph list\n",
                        static_cast<unsigned long long>(id), slot);
            std::fflush(stdout);
        }
        sent[id] = now;
    }
}

} // namespace

// The Ritual Altars' talk scripts (ESD t210060..t210110) open with a test of the player's inventory: ESD function 0x2f
// (0x6f in the bytecode) called with (3, chalice goods id, 0, 0, 0) for every chalice, OR'ed, and the altar answers "A
// Holy Chalice is required to conduct a ritual." (text 10011120) when none is owned. The count behind it is the
// inventory's (FUN_014d9310(inventory + 0x328, type, id), the one call in the ESD function dispatcher, 0x203eaea).
// Noxde's tool avoids the refusal by writing a ready slot into the save; with the community list on and loaded this
// answers 1 for the Pthumeru Chalice (6109) to that one call when the inventory holds none, so the altar offers its menu
// and the glyph search. No item is ever added; every other count is the game's.
constexpr std::uint64_t kEsdCountCall = coop::sites::kChaliceTheRitualAltarSInventoryTestCommunityGlyp.off;
constexpr std::uint64_t kInventoryCount = 0x14d9310;
constexpr std::uint64_t kItemTypeTable = 0x49250e0;  // ESD item type (1..) -> the inventory's type; [3] = goods

BB_COOP_SYSV std::uint32_t EsdItemCountHook(u64 inventory, std::uint32_t type, std::uint32_t id) {
    const std::uint32_t real = reinterpret_cast<std::uint32_t(BB_COOP_SYSV*)(u64, std::uint32_t, std::uint32_t)>(Guest(kInventoryCount))(
        inventory, type, id);
    if (real != 0 || id != 6109 || !DbOn() || !g_db_ready.load(std::memory_order_acquire)) return real;
    std::uint32_t goods_type = 0;
    if (!SafeGet(Guest(kItemTypeTable) + 12, &goods_type) || type != goods_type) return real;
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
        std::printf("[coop] Party: chalice: community glyphs: no chalice owned; the Ritual Altar's inventory test counts the "
                    "Pthumeru Chalice for the glyph search (nothing is added to the inventory)\n");
        std::fflush(stdout);
    }
    return 1;
}

void InstallEsdCount() {
    static bool done = false;
    if (done) return;
    done = true;
    HookCallSite(coop::sites::kChaliceTheRitualAltarSInventoryTestCommunityGlyp, reinterpret_cast<const void*>(&EsdItemCountHook));
}

// No party (solo): the community glyph list only. The same menu hooks as the party's, and a tick of its own
// (lamp_travel.cpp's main-thread tick calls SoloTick). Every callback is a no-op while the switch is off.
void InstallSolo() {
    static bool done = false;
    if (done) return;
    done = true;
    BbGameMenu::SetTextOverride(&AltarText);
    BbGameMenu::SetImeChoices(&GlyphChoices);
    BbGameMenu::SetImeClosed(&GlyphClosed);
    InstallEsdCount();
    std::printf("[coop] Party: chalice: community glyph list hooks installed (no party; bbport.ini chalice_glyphdb)\n");
    std::fflush(stdout);
}

void SoloTick() {
    static double next = 0;
    if (PartyRequested() || (!DbOn() && !g_list_text.load(std::memory_order_acquire))) return;
    const double now = Seconds();
    if (now < next) return;
    next = now + 2.0;
    const GameSnapshot g = ReadGameState(false);
    if (!g.world_up || g.loading) return;
    const State s = Read();
    if (!s.valid) return;
    HostGlyphList(s, "you");
}

void Tick(bool host) {
    static double next = 0;
    static State last;
    const double now = Seconds();
    if (now < next) {
        return;
    }
    next = now + 2.0;
    const GameSnapshot g = ReadGameState(false);
    if (!g.world_up || g.loading) {
        return;
    }
    const State s = Read();
    if (!s.valid) {
        return;
    }
    {
        // The game's current ChannelId (FrpgNetMan +0xa88: what summon messages and signs carry).
        static std::uint64_t last_net_channel = 1;
        std::uint64_t net = 0, ch = 0;
        const std::uint64_t at = Guest(0x553b120);
        if (at && SafeGet(at, &net) && net && SafeGet(net + 0xa88, &ch) && ch != last_net_channel) {
            last_net_channel = ch;
            // Compared with the carried host's dungeon only in a dungeon (area 29): elsewhere the
            // game leaves +0xa88 as the last map load set it.
            const std::uint64_t carried = (g.map_id >> 24) == 29 ? g_carried.load() : 0;
            std::printf("[coop] Party: chalice: FrpgNetMan ChannelId 0x%llx (%llu)%s\n", static_cast<unsigned long long>(ch),
                        static_cast<unsigned long long>(ch),
                        carried && ch == carried ? ", the host's dungeon" : carried ? ", NOT the host's dungeon" : "");
            std::fflush(stdout);
        }
    }
    if (host) {
        // The party's dungeon: another member's newest ritual (within an hour) that the host's
        // current slot does not hold already.
        bbnet::party::ChannelBoard::Channel c;
        std::string member, name;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            name = g_host_name;
        }
        const bool any = !name.empty() && !ListOn() &&
                         bbnet::party::FromApi::instance().channels().latest_ritual(name, std::chrono::hours(1), &c, &member) &&
                         c.glyph.size() == kGlyphLength && !(s.load_mode == 0 && s.slot >= 0 && s.channel == c.id);
        static std::string shown;
        const std::string key = any ? c.glyph + "/" + member : "";
        if (key != shown) {
            shown = key;
            g_party_dungeon.store(false, std::memory_order_release);
            if (any) {
                std::snprintf(g_party_glyph, sizeof g_party_glyph, "%s", c.glyph.c_str());
                CopyU16(g_party_label, sizeof g_party_label / sizeof g_party_label[0], "Enter the party's dungeon");
                CopyU16(g_party_help, sizeof g_party_help / sizeof g_party_help[0],
                        "Enter the Chalice Dungeon " + member + " made (glyph " + c.glyph + ") with the party.");
                g_party_dungeon.store(true, std::memory_order_release);
            }
            std::printf("[coop] Party: chalice: party dungeon at the altar: %s\n",
                        any ? (std::to_string(c.id) + " by " + member + ", glyph " + c.glyph).c_str() : "none");
            std::fflush(stdout);
        }
    }
    if (host) {
        HostGlyphList(s, name_for_list());
    }
    if (!host) {
        GuestSlotForms(s, now);
    }
    if (!host && s.slot >= 0 && s.channel && (s.load_mode == 0 || s.slot != 0)) {
        // A guest's own ritual dungeon: its FormData for the host's board (a shared fixed dungeon is
        // never uploaded; the host's glyph join and a summon need it). Once per dungeon and minute.
        // Also while summoned (load mode 1) from its own ritual slot (1..): a guest that title-joined
        // never stands in its own world (live g1b: no FormData, no party dungeon at the host's
        // altar); slot 0 in load mode 1 is the host's quick-joined dungeon, not the guest's.
        static std::uint64_t sent_for = 0;
        static double sent_at = -100;
        if (sent_for != s.channel || now - sent_at >= 60.0) {
            const std::vector<std::uint8_t> fd = SlotFormData(s.slot);
            if (!fd.empty()) {
                const std::string b64 = bbnet::party::b64_encode(fd.data(), fd.size());
                std::lock_guard<std::mutex> lk(g_mu);
                g_form_queue.push_back("{" + std::string("\"id\":\"") + std::to_string(s.channel) + "\",\"form\":\"" + b64 + "\"}");
                while (g_form_queue.size() > 16) g_form_queue.pop_front();
                if (sent_for != s.channel) {
                    std::printf("[coop] Party: chalice: dungeon %llu: FormData of slot %d (%zu bytes) for the host's board\n",
                                static_cast<unsigned long long>(s.channel), s.slot, fd.size());
                    std::fflush(stdout);
                }
                sent_for = s.channel;
                sent_at = now;
            }
        }
    }
    if (host && s.load_mode == 0 && s.slot >= 0 && (g.map_id >> 24) == 29) {
        // The game's own id for this dungeon is one the board cannot hold (Nightwatch's uploads:
        // 0x80e3...; the slot record then reads "none" too), so no summon could carry it and the host
        // refused every guest ("no ChannelId on the board"). The dungeon goes on the board under an id
        // made of its FormData (the helper's layout) and the summon carries that.
        const std::uint64_t real = RawNetChannel();
        const bool force = std::getenv("BB_CHALICE_ALIAS_TEST") != nullptr;
        if (!NoChannel(real) && (!BoardChannel(real) || force) && g_alias_real.load() != real) {
            const std::vector<std::uint8_t> fd = SlotFormData(s.slot);
            if (!fd.empty()) {
                const std::string b64 = bbnet::party::b64_encode(fd.data(), fd.size());
                bbnet::party::ChannelBoard& board = bbnet::party::FromApi::instance().channels();
                const std::uint64_t alias = bbnet::party::ChannelBoard::IdOf(b64);
                std::string name;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    name = g_host_name;
                }
                if (board.known(alias) || board.adopt(alias, b64, name.empty() ? "host" : name)) {
                    g_alias_board.store(alias);
                    g_alias_real.store(real);
                    std::printf("[coop] Party: chalice: the game's dungeon id 0x%llx cannot ride the board: summons carry %llu "
                                "(slot %d's FormData, %zu bytes)\n",
                                static_cast<unsigned long long>(real), static_cast<unsigned long long>(alias), s.slot, fd.size());
                    std::fflush(stdout);
                }
            } else {
                static double warned = -100;
                if (now - warned > 30.0) {
                    warned = now;
                    std::printf("[coop] Party: chalice: the game's dungeon id 0x%llx cannot ride the board and slot %d has no FormData yet\n",
                                static_cast<unsigned long long>(real), s.slot);
                    std::fflush(stdout);
                }
            }
        }
    }
    if (host && s.load_mode == 0 && s.slot >= 0 && s.channel) {
        // The host's dungeon on the channel board with its FormData: a shared fixed dungeon was
        // joined through search and never uploaded, so the board's entry had none and a summoned
        // member's quick join built nothing (live: the guest fell through an empty map).
        static std::uint64_t done_for = 0;
        if (done_for != s.channel) {
            bbnet::party::ChannelBoard& board = bbnet::party::FromApi::instance().channels();
            if (!board.known(s.channel)) {
                // Entered from an earlier session's ritual (the board is new each session).
                const std::vector<std::uint8_t> fd = SlotFormData(s.slot);
                std::string name;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    name = g_host_name;
                }
                if (!fd.empty()) {
                    board.adopt(s.channel, bbnet::party::b64_encode(fd.data(), fd.size()), name.empty() ? "host" : name);
                }
            }
            if (board.known(s.channel)) {
                const std::vector<std::uint8_t> fd = SlotFormData(s.slot);
                const std::string b64 = fd.empty() ? "" : bbnet::party::b64_encode(fd.data(), fd.size());
                if (!b64.empty() && board.form_data(s.channel).empty()) {
                    const bool ok = board.set_form_data(s.channel, b64);
                    std::printf("[coop] Party: chalice: dungeon %llu: FormData from slot %d's record (%zu bytes) %s\n",
                                static_cast<unsigned long long>(s.channel), s.slot, fd.size(),
                                ok ? "on the board" : "NOT taken");
                    std::fflush(stdout);
                }
                done_for = s.channel;
            }
        }
    }
    {
        // Every member's chalices (the host's and, since any member may perform the ritual,
        // each guest's): sent when they change, and every 60 s for members that (re)joined.
        std::vector<std::uint32_t> own;
        for (std::uint32_t id : kChaliceGoods) {
            if (GoodsCount(id) > 0) {
                own.push_back(id);
            }
        }
        std::lock_guard<std::mutex> lk(g_mu);
        if (own != g_host_goods || now - g_host_sent_at >= 60.0) {
            if (own != g_host_goods) {
                std::printf("[coop] Party: chalice: the %s owns %zu chalice(s)\n", host ? "host" : "guest", own.size());
                std::fflush(stdout);
            }
            g_host_goods = own;
            g_host_pending = own;
            g_host_dirty = true;
            g_host_sent_at = now;
        }
    }
    if (s.load_mode == 0) {
        // In the own world (a host always): the peers' chalices this game lacks.
        std::vector<std::uint32_t> want;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_guest_dirty) {
                want = g_guest_goods;
                g_guest_dirty = false;
            }
        }
        // bbport.ini party_member_gifts off (this player's own, read live): none is taken.
        if (!want.empty() && !BbSettings::Get().party_member_gifts.load(std::memory_order_relaxed)) {
            static bool said = false;
            if (!said) {
                said = true;
                std::printf("[coop] Party: chalice: the party members' chalices are not taken (party_member_gifts off)\n");
                std::fflush(stdout);
            }
            want.clear();
        }
        for (std::uint32_t id : want) {
            if (IsChaliceGoods(id) && GoodsCount(id) == 0) {
                const bool ok = GiveGoods(id, 1);
                std::printf("[coop] Party: chalice: a party member's chalice %u %s\n", id, ok ? "given" : "NOT given");
                std::fflush(stdout);
            }
        }
    }
    if (s.load_mode == 0) {
        g_local.store(s.slot >= 0 ? s.channel : 0);
    }
    {
        // The chalice of the dungeon the game is in (the launcher's status line): the own slot with that ChannelId (its live
        // helper / record), else the board's FormData for it (the host's board; a guest's board is empty, so a guest
        // summoned into the host's dungeon reports none).
        std::uint32_t here = 0;
        if (((g.map_id >> 24) & 0xff) == 29) {
            const std::uint64_t ch = CurrentDungeon();
            if (ch) {
                for (const auto& [slot, id] : OwnDungeons()) {
                    if (id != ch) continue;
                    const std::vector<std::uint8_t> fd = SlotFormData(slot);
                    if (!fd.empty()) here = glyphs::GoodsOfForm(bbnet::party::b64_encode(fd.data(), fd.size()));
                    break;
                }
                if (here == 0) here = glyphs::GoodsOfForm(bbnet::party::FromApi::instance().channels().form_data(ch));
            }
        }
        g_here_goods.store(here, std::memory_order_relaxed);
    }
    // The summon request a guest's game got (SummonStepManager [FrpgNetMan+0xc50] +0x158, the
    // passive list: entry +0xc8 state (2 = invited), +0x38 the host's map, +0xb0/+0xb8 room data,
    // +0xc0 the channel request made from the message's ChannelId (0x14ba340), whose +0x10 is the id).
    {
        std::uint64_t net = 0, ssm = 0, head = 0;
        const std::uint64_t at = Guest(0x553b120);
        if (at && SafeGet(at, &net) && net && SafeGet(net + 0xc50, &ssm) && ssm && SafeGet(ssm + 0x158, &head) && head) {
            std::uint64_t node = 0;
            SafeGet(head, &node);
            static std::string last_seen;
            std::string now_seen;
            for (int n = 0; node && node != head && n < 8; ++n) {
                std::uint64_t entry = 0, next = 0, chan = 0, chan_id = 0;
                std::int32_t state = 0, map = 0, size = 0;
                SafeGet(node + 0x10, &entry);
                SafeGet(node, &next);
                if (entry) {
                    SafeGet(entry + 0xc8, &state);
                    SafeGet(entry + 0x38, &map);
                    SafeGet(entry + 0xb0, &size);
                    SafeGet(entry + 0xc0, &chan);
                    if (chan) SafeGet(chan + 0x10, &chan_id);
                    char b[160];
                    std::snprintf(b, sizeof b, " [state %d, map 0x%08x, room data %d bytes, channel request %s (id %llu)]",
                                  state, static_cast<std::uint32_t>(map), size, chan ? "yes" : "none",
                                  static_cast<unsigned long long>(chan_id));
                    now_seen += b;
                }
                node = next;
            }
            if (now_seen != last_seen) {
                last_seen = now_seen;
                std::printf("[coop] Party: chalice: summon requests:%s\n", now_seen.empty() ? " none" : now_seen.c_str());
                std::fflush(stdout);
            }
        }
    }
    if (s.slot != last.slot || s.channel != last.channel || s.load_mode != last.load_mode) {
        std::printf("[coop] Party: chalice: slot %d, dungeon %llu, load mode %d (map %s)\n", s.slot,
                    static_cast<unsigned long long>(s.channel), s.load_mode, MapName(g.map_id).c_str());
        std::printf("[coop] Party: chalice: slot %d helper: %s\n", s.slot, HelperDump(s.slot).c_str());
        std::fflush(stdout);
        last = s;
    }
}

void SetTestGlyph(const std::string& code) {
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_test_glyph = code;
}

void SetTestTabs(int n) {
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_test_tabs = n;
}

void SetTestWait(int seconds) {
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_test_wait_s = seconds;
}

void SetTestPick(int row) {
    std::lock_guard<std::mutex> lk(g_list_mu);
    g_test_pick = row;
}

bool TakeAltarAutopilot() {
    return g_altar_auto.exchange(false, std::memory_order_acq_rel);
}

void SetHostName(const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_host_name = name;
}

bool PopGuestForm(std::string* body) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_form_queue.empty()) {
        return false;
    }
    *body = g_form_queue.front();
    g_form_queue.pop_front();
    return true;
}

void OnGuestForm(int slot, const std::string& member, const std::string& body) {
    json::Value v;
    std::string err;
    const json::Value* id = nullptr;
    const json::Value* form = nullptr;
    if (!json::parse(body, v, err) || v.type != json::Value::Type::Object || !(id = v.find("id")) ||
        id->type != json::Value::Type::String || !(form = v.find("form")) || form->type != json::Value::Type::String ||
        form->string.size() > 4096) {
        std::printf("[coop] Party: chalice: FormData event from slot %d refused (malformed)\n", slot);
        std::fflush(stdout);
        return;
    }
    const std::uint64_t channel = std::strtoull(id->string.c_str(), nullptr, 10);
    if (!channel || member.empty()) {
        return;
    }
    bbnet::party::ChannelBoard& board = bbnet::party::FromApi::instance().channels();
    // A dungeon the board does not know (an earlier session's ritual) is added; one it knows
    // without a FormData (a shared fixed dungeon a ritual made by search) gets it; an uploaded
    // one is never replaced.
    const char* what = "already on the board";
    if (!board.known(channel)) {
        what = board.adopt(channel, form->string, member) ? "added to the board" : "refused";
    } else if (board.form_data(channel).empty()) {
        what = board.set_form_data(channel, form->string) ? "on the board" : "refused";
    }
    const json::Value* cur = v.find("cur");
    const bool current = !cur || cur->type != json::Value::Type::Number || cur->number != 0;
    if (board.known(channel) && current) {
        board.note_made(member, channel);  // the party's dungeon at the host's altar
    }
    static std::string last;
    const std::string line = std::to_string(channel) + "/" + member + "/" + what;
    if (line != last) {
        last = line;
        std::printf("[coop] Party: chalice: dungeon %llu of %s (slot %d): FormData %s\n", static_cast<unsigned long long>(channel),
                    member.c_str(), slot, what);
        std::fflush(stdout);
    }
}

std::uint64_t LocalChannel() {
    return g_local.load();
}

std::uint64_t RawNetChannel() {
    std::uint64_t net = 0, ch = 0;
    const std::uint64_t at = Guest(0x553b120);
    return at && SafeGet(at, &net) && net && SafeGet(net + 0xa88, &ch) ? ch : 0;
}

std::uint64_t BoardChannelFor(std::uint64_t real) {
    if (NoChannel(real)) return 0x8000000000000000ull;
    if (g_alias_real.load() == real && g_alias_board.load() != 0) return g_alias_board.load();
    if (BoardChannel(real) && !std::getenv("BB_CHALICE_ALIAS_TEST")) return real;
    return 0x8000000000000000ull;  // the alias is not made yet: the summon waits
}

std::uint64_t CurrentDungeon() {
    std::uint64_t net = 0, ch = 0;
    const std::uint64_t at = Guest(0x553b120);
    if (at && SafeGet(at, &net) && net && SafeGet(net + 0xa88, &ch)) {
        return ChannelFromDwords(static_cast<std::uint32_t>(ch), static_cast<std::uint32_t>(ch >> 32));
    }
    return 0;
}

std::uint32_t CurrentDungeonGoods() {
    return g_here_goods.load(std::memory_order_relaxed);
}

bool PopHostGoods(std::vector<std::uint32_t>* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_host_dirty) {
        return false;
    }
    g_host_dirty = false;
    *out = g_host_pending;
    return true;
}

void RequestGuestGoods(const std::vector<std::uint32_t>& ids) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_guest_dirty) {
        g_guest_goods.clear();  // lists that arrive before the next Tick (several guests) add up
    }
    for (std::uint32_t id : ids) {
        if (IsChaliceGoods(id) && std::find(g_guest_goods.begin(), g_guest_goods.end(), id) == g_guest_goods.end()) {
            g_guest_goods.push_back(id);
        }
    }
    g_guest_dirty = true;
}

} // namespace coop::chalice
#endif
