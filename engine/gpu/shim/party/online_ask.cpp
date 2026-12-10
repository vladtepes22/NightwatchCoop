// Nightwatch online features, game side: the launcher's in-game questions (online_ask.h).
#include "online_ask.h"
#include "online_signals.h"

#include "party_async_io.h"
#include "party_split.h"
#include "party_gather_rules.h"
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
    int reopens = 0;  // answers within kInputIgnoreS ignored so far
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

// The title (friends.md F 3, friends-review T1): once a guest's requests waited BB_PARTY_LOGIN_WAIT for the host in
// vain, the game's login error dialog (sign-in error table 0x53be670, login stage 0x3C: code 0x259 "A network error
// occurred" 401501 and any other code 401503, both kind 0 = OK / CANCEL) shows our text instead (TitleQuestion): the
// Nightwatch VPN question only while the launcher says the host is live (party_command.json "online_host": it sees the
// host's hello, so it can move the party), otherwise "<host> isn't hosting right now" (a stale code; no VPN offer).
// On the VPN question OK retries the login: that request is the YES (RemoteGuest::set_retry_holds keeps it waiting for
// the link while the launcher moves the party; the launcher saying the host is gone releases it). Starting offline
// (CANCEL) is the NO. The game's texts come back as soon as the link is up, or once the world is up. Only with
// BB_ONLINE_HELP=1 (online features on); BB_ONLINE_JOIN_ID names the answer, BB_ONLINE_HOST_NAME the host.
struct Title {
    TitleQuestion rules;
    TitleText shown = TitleText::Game;
    bool swapped = false, holds = false;
    double patched_at = 0, pressed_at = 0;  // test aid BB_ONLINE_ASK_TEST: OK (yes) or CANCEL (no) on the dialog
    int presses = 0;
} g_title;
constexpr std::uint64_t kLoginTextAddrs[] = {0x53be930 + 0x10, 0x53be9b0 + 0x10};  // records 22 and 26 (+0x10 text id)
constexpr std::uint32_t kLoginTexts[] = {401501, 401503};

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
    static const bool help = [] {
        const char* v = std::getenv("BB_ONLINE_HELP");
        return v && v[0] == '1';
    }();
    if (!help) return;
    bbnet::party::RemoteGuest* rg = bbnet::party::remote_guest();
    if (!rg) return;
    static const std::string join_id = [] {
        const char* v = std::getenv("BB_ONLINE_JOIN_ID");
        return v && ValidId(v) ? std::string(v) : std::string("00000000");
    }();
    Title& t = g_title;
    const HostWord word = GetHostWord();
    const TitleStep step = t.rules.Feed(rg->link_wait_expired(), word, rg->retries_after_wait(), world_up);
    if (step.text != t.shown) {
        const char* host = std::getenv("BB_ONLINE_HOST_NAME");
        const std::string h = host ? host : "";
        if (step.text == TitleText::Vpn) {
            const char* inst = std::getenv("BB_ONLINE_VPN_MISSING");
            const bool install = inst && inst[0] == '1';
            BbGameMenu::Pages::SetOnlineQuestion(TitleUnreachableEnglish(h, install), TitleUnreachableRussian(h, install));
        } else if (step.text == TitleText::NotHosting) {
            BbGameMenu::Pages::SetOnlineQuestion(TitleNotHostingEnglish(h), TitleNotHostingRussian(h));
        }
        const bool ours = step.text != TitleText::Game;
        if (ours != t.swapped && SwapLoginTexts(ours)) t.swapped = ours;
        if (ours && t.shown == TitleText::Game) {
            t.patched_at = now;
            t.presses = 0;
        }
        Log("the host did not answer in time: the login dialog %s (launcher: %s)",
            step.text == TitleText::Vpn          ? "asks about the Nightwatch VPN"
            : step.text == TitleText::NotHosting ? "says the host isn't hosting (no VPN offer)"
                                                 : "has the game's own texts again",
            word == HostWord::Live ? "host live" : word == HostWord::Gone ? "host gone" : "no word");
        t.shown = step.text;
    }
    if (step.holds != t.holds) {
        rg->set_retry_holds(step.holds);
        t.holds = step.holds;
        if (!step.holds && t.shown == TitleText::NotHosting) Log("the login no longer waits for a move (the launcher can't move the party)");
    }
    if (step.answer) {
        Ask a;
        a.id = join_id;
        a.kind = AskKind::Unreachable;
        Answer(a, step.answer);
    }
    // Test aid: OK = Cross; CANCEL = Right, then Cross (the cursor starts on OK). One answer per text: later presses
    // would land on the title menu.
    if (const char* test = TestAnswer(); test && t.shown == TitleText::Vpn && now - t.patched_at > 5.0 &&
                                         now - t.pressed_at > 3.0 && t.presses < (test[0] == 'y' ? 1 : 2)) {
        t.pressed_at = now;
        const bool cross = test[0] == 'y' || t.presses % 2 == 1;
        ++t.presses;
        runtime_pad_director_press(cross ? coop::kPadCross : coop::kPadRight);
        g_open.release_at = now + 0.25;
        Log("test: %s on the login dialog (%s)", test[0] == 'y' ? "OK" : "CANCEL", cross ? "Cross" : "Right");
    }
}

// The host's move request waits as a banner (ParkedAsk): the party alert when it comes, a reminder notice every 90 s.
void ParkedTick(double now) {
    static double reminded_at = 0, parked_at = 0;
    static std::string reminded_id;
    Ask fresh;
    if (TakeFreshParked(&fresh)) {
        party::status::SetAlert(ParkedBannerEnglish(fresh));
        Log("%s %s: parked (banner; answered from System > Party Settings)", AskKindName(fresh.kind), fresh.id.c_str());
        reminded_at = parked_at = now;
        reminded_id = fresh.id;
    }
    std::string who;
    if (!ParkedRequest(&who)) return;
    if (now - reminded_at >= 90.0) {
        reminded_at = now;
        Ask a;
        a.who = who;
        party::status::SetLastEvent(ParkedReminderEnglish(a));
    }
    // Test aid: the player opens it from the menu after 3 s.
    if (TestAnswer() && now - parked_at > 3.0 && OpenParked()) Log("test: the move request opened from the menu");
}

}  // namespace

void Tick(double now, bool world_up) {
    Open& o = g_open;
    TitleTick(now, world_up);
    signals::Tick(now, world_up);  // F2 rows 9 / 10 / 11 (online_signals.h)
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
    // headless smoke) the game asks itself that question as the launcher would (who "Tester"; a move_host one parks), so a
    // test covers the banner, the menu, NO first and the input delay.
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
    ParkedTick(now);
    if (!o.active) {
        if (!world_up) return;
        if (TakeOpenedParked(&o.ask)) {
            Log("ask %s %s opened by the player", AskKindName(o.ask.kind), o.ask.id.c_str());
        } else if (PopAsk(&o.ask)) {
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
        o.reopens = 0;
    }
    if (!o.dialog) {
        if (now - o.asked_at > 120.0) {  // the menu never came free (a long cutscene, the player in a menu)
            o.active = false;
            Answer(o.ask, "closed");
            return;
        }
        if (!world_up) return;
        BbGameMenu::Pages::SetOnlineQuestion(QuestionEnglish(o.ask), QuestionRussian(o.ask));
        o.dialog = coop::split::AskYesNo(BbGameMenu::Pages::OnlineQuestionText(), o.no_first);
        if (o.dialog) {
            o.opened_at = now;
            o.test_at = now;
            if (o.reopens == 0)
                Log("%s %s: question open (%s first)", AskKindName(o.ask.kind), o.ask.id.c_str(), o.no_first ? "NO" : "YES");
        }
        return;
    }
    const int r = ResultOf(coop::split::QuestionResult(o.dialog), o.no_first);
    if ((r == 1 || r == 2) && IgnoreAnswer(now - o.opened_at, o.reopens)) {
        // A press meant for the game (a stray Cross mid-fight): the question opens again.
        ++o.reopens;
        o.dialog = 0;
        Log("%s %s: an answer within %.1f s of opening ignored, the question opens again", AskKindName(o.ask.kind),
            o.ask.id.c_str(), kInputIgnoreS);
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
            coop::gather::QuestionState(r, coop::split::DialogUp(), now - o.opened_at, now - o.asked_at);
        if (qs == coop::gather::Question::Open) return;
        o.active = false;
        Answer(o.ask, "closed");
        return;
    }
    o.active = false;
    Answer(o.ask, r == 1 ? "yes" : r == 2 ? "no" : "closed");
}

}  // namespace party::online
