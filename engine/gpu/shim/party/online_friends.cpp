// Nightwatch online features: the launcher's friends list for the in-game page (online_friends.h).
#include "online_friends.h"

#include "online_ask.h"
#include "../net/json.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>

namespace party::online {

namespace {
bool IsHex32(const std::string& s) {
    if (s.size() != 32) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

std::string Str(const json::Value& o, const char* key) {
    const json::Value* v = o.find(key);
    return v && v->type == json::Value::Type::String ? v->string : std::string();
}
}  // namespace

bool ParseFriends(const std::string& text, std::vector<Friend>* out) {
    out->clear();
    if (text.size() > 64 * 1024) return false;
    json::Value root;
    std::string err;
    if (!json::parse(text, root, err) || root.type != json::Value::Type::Object) return false;
    const json::Value* list = root.find("friends");
    if (!list || list->type != json::Value::Type::Array) return false;
    for (const json::Value& e : list->array) {
        if (out->size() >= kMaxFriends) break;
        if (e.type != json::Value::Type::Object) continue;
        Friend f;
        f.id = Str(e, "id");
        f.state = Str(e, "state");
        if (!IsHex32(f.id) || (f.state != "online" && f.state != "hosting" && f.state != "in_party" && f.state != "offline"))
            continue;
        f.name = CleanName(Str(e, "name"));
        f.line = Str(e, "line");
        std::string clean;
        for (unsigned char c : f.line)
            if (c >= 0x20 && c != 0x7f) clean.push_back(static_cast<char>(c));
        if (clean.size() > 80) {
            std::size_t cut = 80;
            while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0) == 0x80) --cut;
            clean.resize(cut);
        }
        f.line = clean;
        const json::Value* inv = e.find("can_invite");
        f.can_invite = inv && inv->type == json::Value::Type::Bool && inv->boolean;
        const json::Value* restart = e.find("restart");
        f.restart = restart && restart->type == json::Value::Type::Bool && restart->boolean;
        f.why = Str(e, "why");
        if (f.why != "pasted" && f.why != "route" && f.why != "host_only" && f.why != "reconnecting" && f.why != "no_coop" &&
            f.why != "no_code")
            f.why.clear();
        out->push_back(std::move(f));
    }
    return true;
}

std::string FriendHelp(const Friend& f, bool ru) {
    std::string text = f.line;
    auto add = [&](const char* alone, const char* after) { text += text.empty() ? alone : after; };
    if (Invitable(f)) {
        if (f.restart)
            add(ru ? "Нажмите дважды: стать хостом и пригласить (игра перезапустится)" : "Press twice: host a party and invite (the game restarts)",
                ru ? ". Дважды: стать хостом и пригласить (перезапуск)" : ". Press twice: host and invite (restarts)");
        else
            add(ru ? "Нажмите дважды: пригласить в группу" : "Press twice: invite to the party",
                ru ? ". Нажмите дважды: пригласить" : ". Press twice: invite");
        return text;
    }
    if (f.state == "offline" || f.why.empty()) return text;
    if (f.why == "pasted")
        add(ru ? "Приглашает только хост: вы вошли по вставленному коду" : "Only the host can invite: you joined with a pasted code",
            ru ? ". Приглашает только хост (вставленный код)" : ". Only the host invites (pasted code)");
    else if (f.why == "route")
        add(ru ? "Приглашает только хост: группа в VPN или локальной сети" : "Only the host can invite to a VPN or LAN party",
            ru ? ". Приглашает только хост (VPN / LAN)" : ". Only the host invites (VPN / LAN)");
    else if (f.why == "host_only")
        add(ru ? "В эту группу приглашает только хост" : "Only the host can invite to this party",
            ru ? ". Приглашает только хост" : ". Only the host invites");
    else if (f.why == "reconnecting")
        add(ru ? "Связь с хостом восстанавливается: пригласите чуть позже" : "Reconnecting to the host: invite in a moment",
            ru ? ". Связь восстанавливается" : ". Reconnecting to the host");
    else if (f.why == "no_coop")
        add(ru ? "Игра без кооператива: станьте хостом, чтобы приглашать" : "This game has no co-op: host a party to invite",
            ru ? ". Станьте хостом, чтобы приглашать" : ". Host a party to invite");
    else if (f.why == "no_code")
        add(ru ? "Станьте хостом, чтобы приглашать" : "Host a party to invite",
            ru ? ". Станьте хостом, чтобы приглашать" : ". Host a party to invite");
    return text;
}

namespace {
std::mutex g_mu;
std::vector<Friend> g_friends;  // under g_mu
std::filesystem::file_time_type g_stamp{};
std::chrono::steady_clock::time_point g_checked{};
}  // namespace

std::vector<Friend> Friends() {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto now = std::chrono::steady_clock::now();
    if (now - g_checked < std::chrono::seconds(2)) return g_friends;
    g_checked = now;
    const char* user = std::getenv("BB_GPU_USER_DIR");
    if (!user || !*user) return g_friends;
    const std::filesystem::path path = std::filesystem::path(user) / "party_friends.json";
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(path, ec);
    if (ec) {
        g_friends.clear();
        return g_friends;
    }
    if (stamp == g_stamp) return g_friends;
    std::ifstream in(path, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    std::vector<Friend> parsed;
    if (ParseFriends(text, &parsed)) {
        g_friends = std::move(parsed);
        g_stamp = stamp;
    }
    return g_friends;
}

bool InviteFriend(const std::string& id) {
    bool known = false;
    for (const Friend& f : Friends())
        if (f.id == id && f.can_invite) known = true;
    if (!known) return false;
    static std::mt19937_64 rng{std::random_device{}()};
    char rid[17];
    std::snprintf(rid, sizeof rid, "%016llx", static_cast<unsigned long long>(rng()));
    Item it;
    it.id = rid;
    it.type = "invite";
    it.to = id;
    Request(it);
    return true;
}

}  // namespace party::online
