// Nightwatch online features, game side (work/briefs/friends.md pieces D and F): the launcher asks the player a YES / NO
// question in game (party_command.json action "ask"), the game writes the answer back (user\party_requests.json).
// Pure rules (kinds, texts, the request list) for online_ask.cpp and its native test (party-online-ask-test).
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace party::online {

enum class AskKind : std::uint8_t {
    None,
    MoveHost,     // host: a guest can't reach the party; move it to the Nightwatch VPN?
    MoveMember,   // member: the host moves the party to the Nightwatch VPN; restart and follow?
    Invite,       // a friend invites this player (who); `current` set: this player is a guest elsewhere
    InviteHost,   // a hosting player accepts an invite: bring the guests along (count)?
    ComeAlong,    // a guest: its host moves to another party (who -> target); come along?
    Unreachable,  // the guest after its title wait: the host can't be reached; ask the host to move to the VPN?
    Moved,        // a notice, not a question: the host moved the party (who); this game restarts into the join
    // Asked by the game itself (online_signals.cpp, F2 rows 9 / 11), answered like Unreachable:
    NoTraffic,    // the link is up but none of the game's data gets through (UDP blocked); ask the host to move?
    Drops,        // the connection keeps dropping after a working session; ask the host to move?
};

inline AskKind ParseAskKind(const std::string& s) {
    if (s == "move_host") return AskKind::MoveHost;
    if (s == "move_member") return AskKind::MoveMember;
    if (s == "invite") return AskKind::Invite;
    if (s == "invite_host") return AskKind::InviteHost;
    if (s == "come_along") return AskKind::ComeAlong;
    if (s == "unreachable") return AskKind::Unreachable;
    if (s == "moved") return AskKind::Moved;
    if (s == "no_traffic") return AskKind::NoTraffic;
    if (s == "drops") return AskKind::Drops;
    return AskKind::None;
}

inline const char* AskKindName(AskKind k) {
    switch (k) {
    case AskKind::MoveHost: return "move_host";
    case AskKind::MoveMember: return "move_member";
    case AskKind::Invite: return "invite";
    case AskKind::InviteHost: return "invite_host";
    case AskKind::ComeAlong: return "come_along";
    case AskKind::Unreachable: return "unreachable";
    case AskKind::Moved: return "moved";
    case AskKind::NoTraffic: return "no_traffic";
    case AskKind::Drops: return "drops";
    default: return "none";
    }
}

/// A request id from the launcher: 8 to 32 characters of [0-9a-f]. Anything else is refused (it is echoed back).
inline bool ValidId(const std::string& id) {
    if (id.size() < 8 || id.size() > 32) return false;
    for (char c : id)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

/// A player name for a question: printable, at most 24 bytes after cleaning (the launcher has cleaned it already;
/// this keeps a stray control character or an overlong name out of the dialog). Empty: "A player".
inline std::string CleanName(const std::string& in) {
    std::string out;
    for (unsigned char c : in) {
        if (c < 0x20 || c == 0x7f) continue;
        out.push_back(static_cast<char>(c));
    }
    if (out.size() > 24) {
        std::size_t cut = 24;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // not inside a UTF-8 sequence
        out.resize(cut);
    }
    return out.empty() ? std::string("A player") : out;
}

struct Ask {
    std::string id;
    AskKind kind = AskKind::None;
    std::string who;      // the other player's name
    std::string target;   // ComeAlong: the new host's name; Invite: the current host's name ("" none)
    int count = 0;        // InviteHost: guests that would come along
    bool install = false; // the Nightwatch VPN is installed first (the launcher knows it is missing)
};

/// The route's one shared name in every question (user, 10 Dec).
constexpr const char* kVpnName = "the Nightwatch VPN";

/// The question's English text ('\n' = new line). The game shows YES / NO under it.
inline std::string QuestionEnglish(const Ask& a) {
    const std::string w = CleanName(a.who);
    const std::string vpn = kVpnName;
    const std::string inst = a.install ? "\nThis installs " + vpn + " first." : "";
    switch (a.kind) {
    case AskKind::MoveHost:
        return w + " can't reach your party.\nMove the party to " + vpn + "? Everyone is asked; the game restarts." + inst +
               "\nYES: move the party.  NO: keep playing.";
    case AskKind::MoveMember:
        return w + " is moving the party to " + vpn + "." + inst + "\nYES: restart and follow.  NO: stay (you leave the party).";
    case AskKind::Invite:
        if (!a.target.empty())
            return w + " invites you.\nLeave " + CleanName(a.target) + "'s party and join " + w + "?" + inst +
                   "\nYES: join (the game restarts).  NO: not now.";
        return w + " invites you to their party." + inst + "\nYES: join (the game restarts).  NO: not now.";
    case AskKind::InviteHost:
        return "Join " + w + "'s party and bring your " + std::to_string(a.count) + (a.count == 1 ? " guest" : " guests") +
               "?\nEach guest is asked.\nYES: go together (the game restarts).  NO: not now.";
    case AskKind::ComeAlong:
        return w + " is moving to " + CleanName(a.target) + "'s party.\nYES: come along (the game restarts).  NO: stay here.";
    case AskKind::Unreachable:
        return "Can't reach " + w + ".\nUse " + vpn + " and ask " + w + " to switch?" + inst +
               "\nYES: ask.  NO: play offline.";
    case AskKind::NoTraffic:
        return "Connected to " + w + ", but the game's data does not get through.\nUse " + vpn + " and ask " + w +
               " to switch?" + inst + "\nYES: ask.  NO: keep trying.";
    case AskKind::Drops:
        return "The connection keeps dropping.\nMove to " + vpn + "? " + w + " is asked to switch." + inst +
               "\nYES: ask.  NO: keep playing.";
    default: return {};
    }
}

/// The same in Russian (the port's second language).
inline std::string QuestionRussian(const Ask& a) {
    const std::string w = CleanName(a.who);
    const std::string vpn = "Nightwatch VPN";
    const std::string inst = a.install ? "\nСначала будет установлен " + vpn + "." : "";
    switch (a.kind) {
    case AskKind::MoveHost:
        return w + " не может подключиться к вашей группе.\nПеренести группу в " + vpn + "? Спросят всех; игра перезапустится." +
               inst + "\nДА: перенести.  НЕТ: играть дальше.";
    case AskKind::MoveMember:
        return w + " переносит группу в " + vpn + "." + inst + "\nДА: перезапустить и следовать.  НЕТ: остаться (вы покинете группу).";
    case AskKind::Invite:
        if (!a.target.empty())
            return w + " приглашает вас.\nПокинуть группу " + CleanName(a.target) + " и присоединиться к " + w + "?" + inst +
                   "\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
        return w + " приглашает вас в свою группу." + inst + "\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
    case AskKind::InviteHost:
        return "Присоединиться к группе " + w + " вместе с вашими гостями (" + std::to_string(a.count) +
               ")?\nСпросят каждого гостя.\nДА: идти вместе (игра перезапустится).  НЕТ: не сейчас.";
    case AskKind::ComeAlong:
        return w + " переходит в группу " + CleanName(a.target) + ".\nДА: идти вместе (игра перезапустится).  НЕТ: остаться.";
    case AskKind::Unreachable:
        return "Не удаётся подключиться к " + w + ".\nИспользовать " + vpn + " и попросить " + w + " переключиться?" + inst +
               "\nДА: попросить.  НЕТ: играть офлайн.";
    case AskKind::NoTraffic:
        return "Связь с " + w + " есть, но данные игры не проходят.\nИспользовать " + vpn + " и попросить " + w +
               " переключиться?" + inst + "\nДА: попросить.  НЕТ: пробовать дальше.";
    case AskKind::Drops:
        return "Соединение постоянно обрывается.\nПерейти в " + vpn + "? " + w + " получит просьбу переключиться." + inst +
               "\nДА: попросить.  НЕТ: играть дальше.";
    default: return {};
    }
}

/// The notice of AskKind::Moved (the party alert, first line its title): the guest's request was answered while it
/// played alone; the launcher closes the game cleanly a few seconds later and starts it again into the join.
inline std::string MovedNoticeEnglish(const std::string& host) {
    return CleanName(host) + " moved the party to " + std::string(kVpnName) + ".\nJoining...";
}

/// The title's login dialog after the guest waited for the host in vain (OK = 2 / CANCEL = 3, friends.md F 3):
/// replaces the game's "Failed to log in" text while the online features can move the party.
inline std::string TitleUnreachableEnglish(const std::string& host, bool install) {
    const std::string h = host.empty() ? std::string("the host") : CleanName(host);
    return "Can't reach " + h + ".\nUse " + std::string(kVpnName) + " and ask " + h + " to switch?" +
           (install ? "\nThis installs " + std::string(kVpnName) + " first." : std::string()) +
           "\nOK: yes, ask.  CANCEL: play offline.";
}
inline std::string TitleUnreachableRussian(const std::string& host, bool install) {
    const std::string h = host.empty() ? std::string("хосту") : CleanName(host);
    return "Не удаётся подключиться к " + h + ".\nИспользовать Nightwatch VPN и попросить " + h + " переключиться?" +
           (install ? std::string("\nСначала будет установлен Nightwatch VPN.") : std::string()) +
           "\nOK: да, попросить.  ОТМЕНА: играть офлайн.";
}

/// The host's reachability for party_status.json "reach" (friends.md E learning): "open" (a port open to the Internet),
/// "cone" (no open port, endpoint-independent mapping: punching works), "hard" (symmetric mapping), "blocked" (no STUN
/// answer at all), "" (not checked: a LAN / VPN host).
inline const char* ReachWord(bool checked, bool port_open, bool stun_answered, bool symmetric) {
    if (!checked) return "";
    if (port_open) return "open";
    if (!stun_answered) return "blocked";
    return symmetric ? "hard" : "cone";
}

/// JSON string escaping for the request file (quotes, backslash, control characters).
inline std::string JsonEscape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c < 0x20) {
            char b[8];
            static const char* hex = "0123456789abcdef";
            b[0] = '\\'; b[1] = 'u'; b[2] = '0'; b[3] = '0'; b[4] = hex[c >> 4]; b[5] = hex[c & 15]; b[6] = 0;
            out += b;
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

/// What the game tells the launcher (user\party_requests.json): answers to asks, requests the player made in game (an
/// invite from the Friends page), and connection signals (type "signal", kind "peer_lost": F2 row 10, a guest in the
/// host's world with this one is heard on no path; the launcher asks the host to move the party). The launcher reads the whole list and acts once per id; the game keeps
/// the newest kMaxItems.
struct Item {
    std::string id;
    std::string type;    // "answer" / "invite" / "signal"
    std::string kind;    // answer: the ask's kind; signal: what happened ("peer_lost")
    std::string answer;  // answer: "yes" / "no" / "closed"
    std::string to;      // invite: the friend's key id (as the launcher gave it)
};

class Requests {
public:
    static constexpr std::size_t kMaxItems = 16;
    void Add(Item it) {
        items_.push_back(std::move(it));
        while (items_.size() > kMaxItems) items_.pop_front();
        ++seq_;
    }
    std::uint64_t Seq() const { return seq_; }
    std::string Json() const {
        std::string s = "{\"v\":1,\"seq\":" + std::to_string(seq_) + ",\"items\":[";
        bool first = true;
        for (const Item& it : items_) {
            if (!first) s += ",";
            first = false;
            s += "{\"id\":\"" + JsonEscape(it.id) + "\",\"type\":\"" + JsonEscape(it.type) + "\"";
            if (!it.kind.empty()) s += ",\"kind\":\"" + JsonEscape(it.kind) + "\"";
            if (!it.answer.empty()) s += ",\"answer\":\"" + JsonEscape(it.answer) + "\"";
            if (!it.to.empty()) s += ",\"to\":\"" + JsonEscape(it.to) + "\"";
            s += "}";
        }
        return s + "]}";
    }

private:
    std::deque<Item> items_;
    std::uint64_t seq_ = 0;
};

/// The asks waiting for the player: at most kMaxQueued; a repeated id is ignored; a newer Invite replaces a
/// waiting older Invite (two invites at once: the newer one wins, friends.md D).
class AskQueue {
public:
    static constexpr std::size_t kMaxQueued = 8;
    bool Push(const Ask& a) {
        if (a.kind == AskKind::None || !ValidId(a.id)) return false;
        for (const Ask& q : q_)
            if (q.id == a.id) return false;
        if (a.kind == AskKind::Invite || a.kind == AskKind::InviteHost)
            for (auto it = q_.begin(); it != q_.end();)
                it = (it->kind == AskKind::Invite || it->kind == AskKind::InviteHost) ? q_.erase(it) : it + 1;
        if (q_.size() >= kMaxQueued) return false;
        q_.push_back(a);
        return true;
    }
    /// Drops a waiting ask the launcher cancelled (an invite that expired). True when one was waiting.
    bool Cancel(const std::string& id) {
        for (auto it = q_.begin(); it != q_.end(); ++it)
            if (it->id == id) {
                q_.erase(it);
                return true;
            }
        return false;
    }
    bool Empty() const { return q_.empty(); }
    const Ask& Front() const { return q_.front(); }
    void Pop() { q_.pop_front(); }
    std::size_t Size() const { return q_.size(); }

private:
    std::deque<Ask> q_;
};

}  // namespace party::online
