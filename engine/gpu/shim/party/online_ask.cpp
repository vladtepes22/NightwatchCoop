// Nightwatch online features, game side: the launcher's in-game questions (online_ask.h).
#include "online_ask.h"
#include "online_relay.h"
#include "online_verdict.h"

#include "party_async_io.h"
#include "party_split.h"
#include "party_gather_rules.h"
#include "party_b2.h"
#include "party_hud.h"
#include "seamless_rules.h"
#include "test_newgame.h"
#include "coop_hooks.h"
#include "game_state.h"
#include "../bbport_game_menu_pages.h"
#include "../net/party_transport.h"
#include "party_status.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>

extern "C" void runtime_pad_director_press(std::uint32_t buttons);  // src/runtime_pad.c

namespace party::online {
namespace {

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Online: ") + line + "\n");
}

// Main thread only.
struct Open {
    Ask ask;
    std::uint64_t dialog = 0;
    double opened_at = 0, asked_at = 0;
    bool active = false, no_first = false;
    int strays = 0;       // answers within kInputIgnoreS taken as presses meant for the game so far
    double back_at = 0;   // after a stray press: not before this
    const char* waiting = nullptr;  // why the question waits (logged once per reason)
    // Test aid BB_ONLINE_ASK_TEST=yes|no: answers every question (the first button = Cross; the second = Right, then
    // Cross; NO is first where NoFirst says so: TestPressIsCross).
    int test_step = 0;
    double test_at = 0, release_at = 0;
} g_open;

const char* TestAnswer() {
    static const char* v = std::getenv("BB_ONLINE_ASK_TEST");
    return v && (std::string(v) == "yes" || std::string(v) == "no") ? v : nullptr;
}

void Answer(const Ask& a, const char* answer) {
    Item it;
    it.id = a.id;
    it.type = "answer";
    it.kind = AskKindName(a.kind);
    it.answer = answer;
    Request(it);
    Log("%s %s: %s", AskKindName(a.kind), a.id.c_str(), answer);
}

// The title (friends.md F 3, friends-review T1): while a guest's requests wait BB_PARTY_LOGIN_WAIT for the host (from
// kTitleArmS into the wait, so a normal join that links within seconds never touches it) and once they waited in vain,
// the game's login error dialog (sign-in error table 0x53be670, login stage 0x3C: code 0x259 "A network error occurred"
// 401501 and any other code 401503, both kind 0 = OK / CANCEL) shows our text instead (TitleQuestion), already in place
// when the wait ends: the verdict of the failed join and what the relay of last resort did (online_verdict_rules.h
// TitleEnglish; the text follows the relay's outcome while the dialog waits). OK retries the login, CANCEL plays offline,
// as with the game's own text. When the wait runs out the verdict goes into the log as one line. The dialog only comes
// once the request fails: the game's own request timer is raised on the title meanwhile (party_director.cpp
// TitleRequestTimeout). Only for a join the launcher started (BB_PARTY_SERVER_RELAY set, 0 or 1: the launcher always
// sets it); BB_ONLINE_HOST_NAME names the host (optional). While the launcher says it sees no party for this code
// (party_command.json "online_host" live false: the friend is not hosting, or an old code) the dialog says that instead.
struct Title {
    TitleQuestion rules;
    TitleText shown = TitleText::Game;
    bool swapped = false, expired = false;
    double waiting_since = -1;  // the request's wait for the link began (seen here)
    bool dialog = false;        // a game dialog was up on the last tick (for the log: when it opened)
    relay::Outcome text_relay = relay::Outcome::None;  // the relay outcome the text was written for
    bool text_expired = false;
} g_title;
constexpr std::uint64_t kLoginTextAddrs[] = {0x53be930 + 0x10, 0x53be9b0 + 0x10};  // records 22 and 26 (+0x10 text id)
constexpr std::uint32_t kLoginTexts[] = {401501, 401503};
constexpr double kTitleArmS = 5.0;

verdict::Relay VerdictRelay(relay::Outcome o) {
    switch (o) {
    case relay::Outcome::Off: return verdict::Relay::Off;
    case relay::Outcome::NotAvailable: return verdict::Relay::NotAvailable;
    case relay::Outcome::Trying: return verdict::Relay::Trying;
    case relay::Outcome::Worked: return verdict::Relay::Worked;
    case relay::Outcome::Failed: return verdict::Relay::Failed;
    default: return verdict::Relay::Unknown;
    }
}

/// The verdict's facts for the title as this game knows them now.
verdict::Facts TitleFacts(relay::Outcome* outcome, HostWord word) {
    verdict::Facts f = GuestFacts();
    f.host_live = word == HostWord::Live ? verdict::Tri::Yes : word == HostWord::Gone ? verdict::Tri::No : verdict::Tri::Unknown;
    std::string why;
    *outcome = relay::GuestOutcome(&why);
    f.relay = VerdictRelay(*outcome);
    f.relay_why = why;
    return f;
}

bool SwapLoginTexts(bool ours) {
    const std::uint32_t mine = BbGameMenu::Pages::OnlineQuestionText();
    bool ok = true;
    for (int i = 0; i < 2; ++i) {
        const std::uint32_t from = ours ? kLoginTexts[i] : mine, to = ours ? mine : kLoginTexts[i];
        ok = coop::PatchBytes(kLoginTextAddrs[i], reinterpret_cast<const std::uint8_t*>(&from),
                              reinterpret_cast<const std::uint8_t*>(&to), 4, "online: login dialog text") && ok;
    }
    return ok;
}

void TitleTick(double now, bool world_up) {
    static const bool launcher_join = std::getenv("BB_PARTY_SERVER_RELAY") != nullptr;
    if (!launcher_join) return;
    bbnet::party::RemoteGuest* rg = bbnet::party::remote_guest();
    if (!rg) return;
    Title& t = g_title;
    const bool waiting = rg->link_waiting(), expired = rg->link_wait_expired();
    if (!waiting) t.waiting_since = -1;
    else if (t.waiting_since < 0) t.waiting_since = now;
    const bool armed = waiting && (expired || now - t.waiting_since >= kTitleArmS);
    const HostWord word = GetHostWord();
    const TitleStep step = t.rules.Feed(armed, world_up, word);
    const char* host = std::getenv("BB_ONLINE_HOST_NAME");
    const std::string h = host ? CleanName(host) : "";
    // When the game's dialog opens during or after a wait for the link: only once the wait is over (B11; the request timer
    // raised in party_director.cpp TitleRequestTimeout), never while the request still waits.
    const bool dialog = !world_up && (coop::split::DialogUp() || party::hud::GameDialog());
    if (dialog && !t.dialog && t.waiting_since >= 0)
        Log("title: a dialog opened %.1f s into the wait for the host's link (%s)", now - t.waiting_since,
            expired ? "after the wait ran out" : "BEFORE the wait ran out");
    t.dialog = dialog;
    relay::Outcome outcome;
    const verdict::Facts f = TitleFacts(&outcome, word);
    // The verdict, once per wait that runs out (both logs say what stopped the join; online_verdict_rules.h).
    if (expired && !t.expired)  // longer than Log's buffer
        coop::asyncio::Print("Online: " + verdict::LogLine(f, h.empty() ? "the host" : h) + "\n");
    t.expired = expired;
    if (step.text == TitleText::NotHosting && t.shown != step.text) {
        BbGameMenu::Pages::SetOnlineQuestion(TitleNotHostingEnglish(h), TitleNotHostingRussian(h));
    }
    if (step.text == TitleText::CantReach && (t.shown != step.text || outcome != t.text_relay || expired != t.text_expired)) {
        BbGameMenu::Pages::SetOnlineQuestion(verdict::TitleEnglish(f, h), verdict::TitleRussian(f, h));
        if (t.shown == step.text && outcome != t.text_relay)
            Log("the login's dialog now says what the relay did (relay of last resort: %s)",
                relay::OutcomeWord(outcome)[0] ? relay::OutcomeWord(outcome) : "not tried");
        t.text_relay = outcome;
        t.text_expired = expired;
    }
    if (step.text != t.shown) {
        const bool ours = step.text != TitleText::Game;
        if (ours != t.swapped && SwapLoginTexts(ours)) t.swapped = ours;
        Log("the login %s for the host: its dialog %s (relay of last resort: %s)", expired ? "waited in vain" : "waits",
            step.text == TitleText::NotHosting ? "says the host isn't hosting (the launcher sees no party for this code)"
            : ours                             ? "names the cause and what the relay did"
                                               : "has the game's own texts again",
            relay::OutcomeWord(outcome)[0] ? relay::OutcomeWord(outcome) : "not tried");
        t.shown = step.text;
    }
}

// Seconds since the player last lost HP (a fight), from a read every frame.
double SinceHurt(bool world_up, double now, int* hp_out) {
    static int last_hp = -1;
    static double hurt_at = -1e9;
    const int hp = world_up ? coop::b2::LocalHp() : -1;
    if (last_hp > 0 && hp >= 0 && hp < last_hp) hurt_at = now;
    last_hp = hp;
    if (hp_out) *hp_out = hp;
    return now - hurt_at;
}

// The player's state for NotNowReason (the gather's ReadGuestView without its own refusals).
PlayView ReadPlayView(bool world_up, double since_hurt_s, double since_load_s, int hp) {
    PlayView v;
    v.world_up = world_up;
    v.loading = !world_up;
    if (!world_up) return v;
    v.since_hurt_s = since_hurt_s;
    v.since_load_s = since_load_s;
    v.alive = hp > 0;
    v.spectating = coop::b2::Spectating();
    v.cutscene = coop::CutscenePlaying();
    v.boss_fight = coop::BossBarShown();
    v.travelling = coop::b2::RejoinRunning() || coop::b2::GuestTravelPending() || coop::b2::HostRejoinRunning();
    v.menu = party::hud::GameMenu();
    v.dialog = party::hud::GameDialog() || coop::split::DialogUp();
    return v;
}

}  // namespace

void Tick(double now, bool world_up) {
    Open& o = g_open;
    TitleTick(now, world_up);
    // party_status.json "ng": the world's NG cycle (in a summoned guest's game the host's, which is the party's)
    static double ng_at = 0;
    if (world_up && now >= ng_at) {
        ng_at = now + 2.0;
        if (const int ng = coop::NgCycleLive(); ng >= 0) SetNgCycle(ng);
    }
    if (o.release_at > 0 && now >= o.release_at) {
        runtime_pad_director_press(0);
        o.release_at = 0;
    }
    // Test aid BB_ONLINE_TEST_ASK=<kind>: 20 s after the world is up with a guest in it (or 60 s after it is up alone: the
    // headless smoke) the game asks itself that question as the launcher would (who "Tester"), so a test covers the
    // interruption, NO first and a stray press.
    static const char* self_ask = std::getenv("BB_ONLINE_TEST_ASK");
    static double up_since = -1, world_at = -1;
    if (self_ask && *self_ask && world_up && up_since < 0) {
        if (world_at < 0) world_at = now;
        bool guest_in = now - world_at >= 40.0;
        for (const party::status::Member& m : party::status::Snapshot().members) guest_in = guest_in || (!m.local && m.connected && m.in_world);
        if (guest_in) up_since = now;
    }
    if (self_ask && *self_ask && up_since >= 0 && now - up_since >= 20.0) {
        Ask a;
        a.id = "00000000000000aa";
        a.kind = ParseAskKind(self_ask);
        a.who = "Tester";
        Log("test: the game asks itself %s %s: %s", AskKindName(a.kind), a.id.c_str(), Enqueue(a) ? "queued" : "refused");
        self_ask = nullptr;
    }
    int hp = -1;
    const double since_hurt = SinceHurt(world_up, now, &hp);
    static double world_at_s = -1;  // when the world last came up (-1 while it is down: a load, the title)
    if (!world_up) world_at_s = -1;
    else if (world_at_s < 0) world_at_s = now;
    const double since_load = world_up ? now - world_at_s : 0;
    if (!o.active) {
        if (!world_up) return;
        if (PopAsk(&o.ask)) {
            Log("ask %s %s from the launcher", AskKindName(o.ask.kind), o.ask.id.c_str());
        } else {
            return;
        }
        o.active = true;
        o.dialog = 0;
        o.asked_at = now;
        o.test_step = 0;
        o.test_at = now;
        o.no_first = NoFirst(o.ask.kind);
        o.strays = 0;
        o.back_at = 0;
        o.waiting = nullptr;
    }
    if (!o.dialog) {
        if (now - o.asked_at > MaxWaitS(o.ask.kind)) {  // no calm moment came (a long boss fight, the player in a menu)
            o.active = false;
            Answer(o.ask, "closed");
            return;
        }
        if (TakeCancelled(o.ask.id)) {  // the launcher withdrew it before it could open
            o.active = false;
            Log("%s %s: withdrawn by the launcher before it opened", AskKindName(o.ask.kind), o.ask.id.c_str());
            return;
        }
        if (now < o.back_at) return;
        if (const char* why = NotNowReason(ReadPlayView(world_up, since_hurt, since_load, hp))) {
            if (why != o.waiting) {
                Log("%s %s: waits (%s)", AskKindName(o.ask.kind), o.ask.id.c_str(), why);
                o.waiting = why;
            }
            return;
        }
        BbGameMenu::Pages::SetOnlineQuestion(QuestionEnglish(o.ask), QuestionRussian(o.ask));
        o.dialog = coop::split::AskYesNo(BbGameMenu::Pages::OnlineQuestionText(), o.no_first);
        if (o.dialog) {
            o.opened_at = now;
            o.test_at = now;
            o.test_step = 0;
            Log("%s %s: question open (%s first)%s, %.1f s after it came", AskKindName(o.ask.kind), o.ask.id.c_str(),
                o.no_first ? "NO" : "YES", o.strays ? " again" : "", now - o.asked_at);
        }
        return;
    }
    const int r = ResultOf(coop::split::QuestionResult(o.dialog), o.no_first);
    if ((r == 1 || r == 2) && IgnoreAnswer(now - o.opened_at, o.strays)) {
        // A press meant for the game (a dodge or an attack mid-fight): the box is gone, the controls are the player's, the
        // question comes back later in a calm moment.
        ++o.strays;
        o.dialog = 0;
        o.back_at = now + kStrayBackS;
        o.waiting = nullptr;
        Log("%s %s: an answer %.2f s after opening taken as a press meant for the game: the question comes back in %.0f s",
            AskKindName(o.ask.kind), o.ask.id.c_str(), now - o.opened_at, kStrayBackS);
        return;
    }
    if (r == -1) {
        if (const char* t = TestAnswer(); t && now - o.test_at > 1.5 && o.release_at == 0 && o.test_step < 6) {
            const bool yes = t[0] == 'y';
            runtime_pad_director_press(TestPressIsCross(yes, o.no_first, o.test_step) ? coop::kPadCross : coop::kPadRight);
            o.release_at = now + 0.25;
            o.test_at = now;
            ++o.test_step;
        }
        const coop::gather::Question qs =
            coop::gather::QuestionState(r, coop::split::DialogUp(), now - o.opened_at, now - o.opened_at);
        if (qs == coop::gather::Question::Open) return;
        o.active = false;
        Answer(o.ask, "closed");
        return;
    }
    o.active = false;
    Answer(o.ask, r == 1 ? "yes" : r == 2 ? "no" : "closed");
}

}  // namespace party::online
