// SPDX-License-Identifier: GPL-3.0-or-later
#include "seamless_launcher.h"
#include "party/party_status.h"
#include "party/online_ask.h"
#include "party/online_commands_rules.h"
#include "party/online_relay.h"
#include "party/party_invade.h"
#include "net/json.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <windows.h>
extern "C" void bbgpu_request_quit(void);

namespace SeamlessLauncher {
// One command from the launcher (party_command.json; online_commands_rules.h).
static void Apply(const json::Value& value) {
    using namespace party::status;
    const auto* action = value.find("action");
    const auto* name = value.find("name");
    if (action && action->type == json::Value::Type::String) {
        if (action->string == "leave") RequestLeave();
        else if (action->string == "rejoin") RequestRejoin();
        else if (action->string == "quit") bbgpu_request_quit();
        else if (action->string == "add_guest_code" && name && name->type == json::Value::Type::String)
            RequestAddGuestCode(name->string);
        else if (action->string == "add_relay_code" && name && name->type == json::Value::Type::String)
            RequestAddRelayCode(name->string);
        else if (action->string == "kick" && name && name->type == json::Value::Type::String)
            KickMember(name->string);
        else if (action->string == "new_code") RequestNewCode();
        else if (action->string == "relay_token") {
            // Nightwatch: the relay of last resort (party/online_relay.h): a token from the Worker and the relay's
            // resolved address, at the start of a host's or a guest's run and every few minutes after.
            const auto* token = value.find("token");
            const auto* addr = value.find("addr");
            if (token && token->type == json::Value::Type::String && addr && addr->type == json::Value::Type::String)
                party::online::relay::SetToken(token->string, addr->string, "the launcher");
        }
        else if (action->string == "relay_invader") {
            // Nightwatch: the launcher answered an invade request for this party (it has a password, so the invader has
            // no party key): the one-off secret that invader's relay session proves (party/online_relay.h).
            const auto* key = value.find("key");
            if (key && key->type == json::Value::Type::String) party::online::relay::AddInvader(key->string);
        }
        else if (action->string == "online_host") {
            // Online features (friends-review T1): the launcher sees this join's host in the party's mailbox or not; the
            // title's login dialog says "isn't hosting" while it does not. ("id" from older launchers is ignored.)
            const auto* live = value.find("live");
            if (live && live->type == json::Value::Type::Bool) party::online::SetHostWord(live->boolean);
        } else if (action->string == "ask" || action->string == "cancel_ask") {
            // Online features (party/online_ask.h): a YES / NO question in game; answered in party_requests.json.
            auto text = [&](const char* key) {
                const auto* v = value.find(key);
                return v && v->type == json::Value::Type::String ? v->string : std::string();
            };
            if (action->string == "cancel_ask") {
                party::online::Cancel(text("id"));
            } else {
                party::online::Ask a;
                a.id = text("id");
                a.kind = party::online::ParseAskKind(text("kind"));
                a.who = text("who");
                a.target = text("target");
                a.via = text("via");  // a guest's invite to its host's party (online_ask_rules.h Ask::via)
                const auto* n = value.find("count");
                if (n && n->type == json::Value::Type::Number && n->number >= 0 && n->number <= 8)
                    a.count = static_cast<int>(n->number);
                party::online::Enqueue(a);
            }
        }
    }
}

void Poll() {
    using namespace party::status;
    static auto next = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next || !Enabled()) return;
    next = now + std::chrono::milliseconds(500);
    const char* user = std::getenv("BB_GPU_USER_DIR");
    if (!user || !*user) return;
    const std::filesystem::path root(user);
    // Launcher -> game commands (party/online_commands_rules.h): the file is claimed by a rename before it is read, so a
    // command the launcher writes meanwhile lands in a new file; the commands above the cursor are applied, and the cursor
    // goes back as the ack in party_status.json. The first poll starts from the ack this game's previous process left.
    namespace commands = party::online::commands;
    static commands::Cursor cursor;
    static bool cursor_loaded = false;
    if (!cursor_loaded) {
        cursor_loaded = true;
        std::ifstream previous(root / "party_status.json", std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(previous), {}};
        json::Value status;
        std::string parse_error;
        if (text.size() < commands::kMaxFileBytes && json::parse(text, status, parse_error)) cursor = commands::FromStatus(status);
    }
    const auto command = root / "party_command.json";
    const auto claimed = root / "party_command.claimed.json";
    std::error_code error;
    if (MoveFileExW(command.c_str(), claimed.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::string text;
        if (std::filesystem::file_size(claimed, error) <= commands::kMaxFileBytes && !error) {
            std::ifstream input(claimed, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(input), {});
        }
        std::filesystem::remove(claimed, error);
        json::Value value;
        std::string parse_error;
        if (!text.empty() && json::parse(text, value, parse_error))
            for (const auto& one : commands::Take(value, cursor)) Apply(one);
    }
    const Board board = Snapshot();
    auto value = json::Value::make_object();
    value.set("role", RoleName(board.role));
    value.set("state", StateName(board.state));
    value.set("detail", board.detail);
    value.set("network", board.network);
    value.set("event", board.last_event);
    value.set("alert", board.alert);
    value.set("guest_code", board.guest_code);
    value.set("reach", board.reach);
    value.set("max", board.max_players);  // the party's size limit, host included (0 unknown; the Discord status)
    value.set("ng", party::online::NgCycle());  // 0 = NG, 1..7 = NG+n, -1 unknown (online features)
    // Nightwatch: the relay of last resort (party/online_relay.h). "path": "relay" while it carries a guest's link;
    // "relay": a guest's outcome ("", off, unavailable, trying, worked, failed) or a host's state ("", off, unavailable,
    // registering, registered, failed); "relay_guests": the host's relayed guests now.
    value.set("path", party::online::relay::StatusPath());
    value.set("relay", party::online::relay::StatusRelay());
    value.set("relay_guests", party::online::relay::HostGuests());
    // Nightwatch: the invaders of this world now (pending or in); the host's launcher answers no invade request while
    // as many are there as the host takes.
    value.set("invaders", static_cast<int>(coop::invade::InvaderNames().size()));
    commands::Ack(value, cursor);
    auto members = json::Value::make_array();
    for (const auto& member : board.members) {
        auto item = json::Value::make_object();
        item.set("name", member.name);
        item.set("connected", member.connected);
        item.set("in_world", member.in_world);
        item.set("local", member.local);
        item.set("ping_ms", member.ping_ms);
        item.set("area", member.area);
        item.set("chalice", static_cast<double>(member.chalice));  // local member: the dungeon's chalice goods id, 0 unknown
        item.set("addr", member.addr);  // host: a connected member's address (the launcher's member check)
        members.push(std::move(item));
    }
    value.set("members", std::move(members));
    const auto temp = root / "party_status.json.tmp";
    const auto path = root / "party_status.json";
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    output << json::dump(value);
    output.close();
    if (output) MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    // Game -> launcher: answers and in-game requests (online features), rewritten when a new item came.
    static std::uint64_t written = 0;
    if (const std::uint64_t seq = party::online::RequestsSeq(); seq != written) {
        const auto rtemp = root / "party_requests.json.tmp";
        const auto rpath = root / "party_requests.json";
        std::ofstream r(rtemp, std::ios::binary | std::ios::trunc);
        r << party::online::RequestsJson();
        r.close();
        if (r && MoveFileExW(rtemp.c_str(), rpath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) written = seq;
    }
}
}
