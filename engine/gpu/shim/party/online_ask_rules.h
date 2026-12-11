// Nightwatch online features, game side (work/briefs/friends.md pieces D and F): the launcher asks the player a YES / NO
// question in game (party_command.json action "ask"), the game writes the answer back (user\party_requests.json).
// (11 Dec: the party move to the Nightwatch VPN and its questions are gone; the relay of last resort, online_relay.h,
// needs no question.)
// Pure rules (kinds, texts, the request list) for online_ask.cpp and its native test (party-online-ask-test).
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace party::online {

enum class AskKind : std::uint8_t {
    None,
    Invite,       // a friend invites this player (who); `current` set: this player is a guest elsewhere
    InviteHost,   // a hosting player accepts an invite: bring the guests along (count)?
    ComeAlong,    // a guest: its host moves to another party (who -> target); come along?
};

inline AskKind ParseAskKind(const std::string& s) {
    if (s == "invite") return AskKind::Invite;
    if (s == "invite_host") return AskKind::InviteHost;
    if (s == "come_along") return AskKind::ComeAlong;
    return AskKind::None;
}

inline const char* AskKindName(AskKind k) {
    switch (k) {
    case AskKind::Invite: return "invite";
    case AskKind::InviteHost: return "invite_host";
    case AskKind::ComeAlong: return "come_along";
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
    std::string via;      // Invite / InviteHost: a guest of who's party sent it (user, 11 Dec 2026); "" = who's own invite
};

/// The question's English text ('\n' = new line). The game shows YES / NO under it.
inline std::string QuestionEnglish(const Ask& a) {
    const std::string w = CleanName(a.who);
    switch (a.kind) {
    case AskKind::Invite:
        if (!a.via.empty()) {
            // a guest's invite to its host's party: both names (who = the host)
            const std::string v = CleanName(a.via);
            if (!a.target.empty())
                return v + " invites you to " + w + "'s party.\nLeave " + CleanName(a.target) + "'s party and join " + w + "?" +
                       "\nYES: join (the game restarts).  NO: not now.";
            return v + " invites you to " + w + "'s party." + "\nYES: join (the game restarts).  NO: not now.";
        }
        if (!a.target.empty())
            return w + " invites you.\nLeave " + CleanName(a.target) + "'s party and join " + w + "?" +
                   "\nYES: join (the game restarts).  NO: not now.";
        return w + " invites you to their party." + "\nYES: join (the game restarts).  NO: not now.";
    case AskKind::InviteHost:
        if (!a.via.empty())
            return CleanName(a.via) + " invites you to " + w + "'s party.\nJoin and bring your " + std::to_string(a.count) +
                   (a.count == 1 ? " guest" : " guests") + "? Each guest is asked.\nYES: go together (the game restarts).  NO: not now.";
        return "Join " + w + "'s party and bring your " + std::to_string(a.count) + (a.count == 1 ? " guest" : " guests") +
               "?\nEach guest is asked.\nYES: go together (the game restarts).  NO: not now.";
    case AskKind::ComeAlong:
        return w + " is moving to " + CleanName(a.target) + "'s party.\nYES: come along (the game restarts).  NO: stay here.";
    default: return {};
    }
}

/// The same in Russian (the port's second language).
inline std::string QuestionRussian(const Ask& a) {
    const std::string w = CleanName(a.who);
    switch (a.kind) {
    case AskKind::Invite:
        if (!a.via.empty()) {
            const std::string v = CleanName(a.via);
            if (!a.target.empty())
                return v + " приглашает вас в группу " + w + ".\nПокинуть группу " + CleanName(a.target) + " и присоединиться к " + w + "?" +
                       "\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
            return v + " приглашает вас в группу " + w + ".\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
        }
        if (!a.target.empty())
            return w + " приглашает вас.\nПокинуть группу " + CleanName(a.target) + " и присоединиться к " + w + "?" +
                   "\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
        return w + " приглашает вас в свою группу." + "\nДА: присоединиться (игра перезапустится).  НЕТ: не сейчас.";
    case AskKind::InviteHost:
        if (!a.via.empty())
            return CleanName(a.via) + " приглашает вас в группу " + w + ".\nПрисоединиться вместе с вашими гостями (" +
                   std::to_string(a.count) + ")? Спросят каждого гостя.\nДА: идти вместе (игра перезапустится).  НЕТ: не сейчас.";
        return "Присоединиться к группе " + w + " вместе с вашими гостями (" + std::to_string(a.count) +
               ")?\nСпросят каждого гостя.\nДА: идти вместе (игра перезапустится).  НЕТ: не сейчас.";
    case AskKind::ComeAlong:
        return w + " переходит в группу " + CleanName(a.target) + ".\nДА: идти вместе (игра перезапустится).  НЕТ: остаться.";
    default: return {};
    }
}

/// Which button the cursor starts on (friends-review S2 / UX 8): NO for every question (each YES restarts a game), so a
/// stray Cross never does it.
inline bool NoFirst(AskKind) { return true; }

/// The game's YES / NO dialog with NO first: its buttons are swapped (QuestionResult 1 = the first button). Maps the
/// dialog's result to 1 YES / 2 NO / other closed.
inline int ResultOf(int raw, bool no_first) {
    if (!no_first || (raw != 1 && raw != 2)) return raw;
    return raw == 1 ? 2 : 1;
}

/// When an in-game question opens (user, 10 Dec): at once, interrupting play, in the game's own YES / NO dialog like the
/// gather / travel questions (party_gather.cpp, split::AskYesNo), but not where the dialog could get the player killed or
/// lost: during a load, a cutscene, a boss fight, a travel or another menu / dialog, while dead or watching, or within
/// kHurtCalmS of losing HP (a fight). The question waits for that moment instead, up to MaxWaitS.
struct PlayView {
    bool world_up = false, loading = false;
    bool alive = true, spectating = false;
    bool cutscene = false, boss_fight = false, travelling = false;
    bool menu = false, dialog = false;
    double since_hurt_s = 1e9;  // seconds since the player last lost HP
    double since_load_s = 1e9;  // seconds since the world came up (a load ended)
};
constexpr double kHurtCalmS = 4.0;
// The world is up a moment before the loading screen is gone and the pad is the player's: a question that opened then
// sat on the loading screen and took the first press.
constexpr double kLoadCalmS = 5.0;
/// Why the question waits now (nullptr: open it now).
inline const char* NotNowReason(const PlayView& v) {
    if (!v.world_up || v.loading || v.since_load_s < kLoadCalmS) return "loading";
    if (v.spectating || !v.alive) return "dead";
    if (v.cutscene) return "cutscene";
    if (v.boss_fight) return "boss fight";
    if (v.travelling) return "travelling";
    if (v.since_hurt_s < kHurtCalmS) return "in a fight";
    if (v.menu) return "in a menu";
    if (v.dialog) return "another dialog";
    return nullptr;
}
/// How long a question may wait for that moment before it counts as "closed".
inline double MaxWaitS(AskKind) { return 120.0; }

/// An answer this soon after the question opened is a press meant for the game (a dodge or an attack mid-fight): the box
/// is gone (the press closed it), the player has the controls back at once, and the question comes back after
/// kStrayBackS (and only in a calm moment, NotNowReason). At most kMaxStrays times, then the answer stands.
constexpr double kInputIgnoreS = 1.0;
constexpr double kStrayBackS = 8.0;
constexpr int kMaxStrays = 3;
inline bool IgnoreAnswer(double open_for_s, int strays) { return open_for_s < kInputIgnoreS && strays < kMaxStrays; }

/// Test aid BB_ONLINE_ASK_TEST: the press for step n (0, 1, ...) towards `yes`: Cross on the first button, Right then
/// Cross for the second.
inline bool TestPressIsCross(bool yes, bool no_first, int step) {
    const bool second = yes == no_first;
    return !second || step % 2 == 1;
}

/// What the launcher last said about the host of this join (party_command.json "online_host"): Unknown before it said
/// anything (or online features are off), Live while it sees the host's hello in the party's mailbox, Gone when it does
/// not (the friend is not hosting, or the code is old).
enum class HostWord : std::uint8_t { Unknown, Live, Gone };

/// The title's login dialog when the launcher sees no party for this code (F2 row 7, friends-review T1): the host is
/// not hosting, so no cause or relay talk; OK tries again.
inline std::string TitleNotHostingEnglish(const std::string& host) {
    const std::string h = host.empty() ? std::string("the host") : CleanName(host);
    return "Can't reach " + h + ".\nThey aren't hosting right now, or the party code is old\n(or their launcher's online features are "
           "off). Check the code with them.\nOK: try again.  CANCEL: play offline.";
}
inline std::string TitleNotHostingRussian(const std::string& host) {
    const std::string h = host.empty() ? std::string("хосту") : CleanName(host);
    return "Не удаётся подключиться к " + h + ".\nСейчас группа не открыта, или код группы устарел\n(или в лаунчере хоста "
           "выключены онлайн-функции). Проверьте код.\nOK: ещё раз.  ОТМЕНА: играть офлайн.";
}

/// What the title's login dialog says: the game's own text, ours (the verdict of the failed join and what the relay of
/// last resort did: online_verdict_rules.h TitleEnglish), or "isn't hosting" while the launcher says the host is Gone.
/// OK tries again, CANCEL plays offline, as in the game's own.
enum class TitleText : std::uint8_t { Game, CantReach, NotHosting };

struct TitleStep {
    TitleText text = TitleText::Game;
};

/// The title (friends.md F 3, friends-review T1; the VPN question went with the move, 11 Dec). While the guest's login
/// waits BB_PARTY_LOGIN_WAIT for the party link (`armed`: RemoteGuest::link_waiting from a few seconds into the wait, and
/// once it waited in vain; the text is in place before the wait ends, so the game's dialog never comes up with its own
/// text first) the dialog has our text. The link coming up gives the game its texts back; the world coming up (CANCEL:
/// offline) gives them back for good.
class TitleQuestion {
public:
    TitleStep Feed(bool armed, bool world_up, HostWord word = HostWord::Unknown) {
        TitleStep step;
        if (done_ || !armed) return step;
        if (world_up) {
            done_ = true;
            return step;
        }
        step.text = word == HostWord::Gone ? TitleText::NotHosting : TitleText::CantReach;
        return step;
    }

private:
    bool done_ = false;
};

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

/// What the game tells the launcher (user\party_requests.json): answers to asks and requests the player made in game (an
/// invite from the Friends page). The launcher reads the whole list and acts once per id; the game keeps the newest
/// kMaxItems.
struct Item {
    std::string id;
    std::string type;    // "answer" / "invite"
    std::string kind;    // answer: the ask's kind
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
