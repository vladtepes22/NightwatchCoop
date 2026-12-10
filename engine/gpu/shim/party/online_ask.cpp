// Nightwatch online features, game side: the launcher's in-game questions (online_ask.h).
#include "online_ask.h"

#include "party_async_io.h"
#include "party_split.h"
#include "party_gather_rules.h"
#include "test_newgame.h"
#include "coop_hooks.h"
#include "../bbport_game_menu_pages.h"
#include "../net/party_transport.h"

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

std::mutex g_mu;
AskQueue g_queue;    // under g_mu
Requests g_requests; // under g_mu

// Main thread only.
struct Open {
    Ask ask;
    std::uint64_t dialog = 0;
    double opened_at = 0, asked_at = 0;
    bool active = false;
    // Test aid BB_ONLINE_ASK_TEST=yes|no: answers every question (YES = Cross; NO = Right, then Cross).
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
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_requests.Add(std::move(it));
    }
    Log("%s %s: %s", AskKindName(a.kind), a.id.c_str(), answer);
}

// The title (friends.md F 3): once a guest's requests waited BB_PARTY_LOGIN_WAIT for the host in vain, the game's login
// error dialog (sign-in error table 0x53be670, login stage 0x3C: code 0x259 "A network error occurred" 401501 and any
// other code 401503, both kind 0 = OK / CANCEL) shows our question instead. OK retries the login: that request is the
// YES (RemoteGuest::set_retry_holds keeps it waiting for the link while the launcher moves the party). Starting
// offline (CANCEL) is the NO. The game's texts come back as soon as the link is up. Only with BB_ONLINE_HELP=1 (the
// launcher can move the party: online features on, the host's mailbox known); BB_ONLINE_JOIN_ID names the answer,
// BB_ONLINE_HOST_NAME the host.
struct Title {
    bool patched = false, answered = false;
    std::uint32_t retries = 0;
    double patched_at = 0, pressed_at = 0;  // test aid BB_ONLINE_ASK_TEST: OK (yes) or CANCEL (no) on the dialog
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
    const bool expired = rg->link_wait_expired();
    if (expired && !t.patched && !t.answered) {
        const char* host = std::getenv("BB_ONLINE_HOST_NAME");
        const char* inst = std::getenv("BB_ONLINE_VPN_MISSING");
        const bool install = inst && inst[0] == '1';
        BbGameMenu::Pages::SetOnlineQuestion(TitleUnreachableEnglish(host ? host : "", install),
                                             TitleUnreachableRussian(host ? host : "", install));
        t.retries = rg->retries_after_wait();
        rg->set_retry_holds(true);
        t.patched = SwapLoginTexts(true);
        t.patched_at = now;
        Log("the host did not answer in time: the login dialog asks about the Nightwatch VPN (%s)",
            t.patched ? "texts swapped" : "texts not swapped");
    }
    // OK = Cross; CANCEL = Right, then Cross (the cursor starts on OK). One answer only: later presses would land on the
    // title menu.
    static int presses = 0;
    if (const char* test = TestAnswer(); test && t.patched && !t.answered && now - t.patched_at > 5.0 &&
                                           now - t.pressed_at > 3.0 && presses < (test[0] == 'y' ? 1 : 2)) {
        t.pressed_at = now;
        const bool cross = test[0] == 'y' || presses % 2 == 1;
        ++presses;
        runtime_pad_director_press(cross ? coop::kPadCross : coop::kPadRight);
        g_open.release_at = now + 0.25;
        Log("test: %s on the login dialog (%s)", test[0] == 'y' ? "OK" : "CANCEL", cross ? "Cross" : "Right");
    }
    if (t.patched && !t.answered) {
        Ask a;
        a.id = join_id;
        a.kind = AskKind::Unreachable;
        if (rg->retries_after_wait() > t.retries) {
            t.answered = true;
            Answer(a, "yes");
        } else if (world_up) {
            t.answered = true;
            Answer(a, "no");  // started offline
        }
    }
    if (t.patched && !expired) {  // the link is up: the game's own texts again
        SwapLoginTexts(false);
        rg->set_retry_holds(false);
        t.patched = false;
        Log("the host answered: the login dialog's own texts are back");
    }
}

}  // namespace

bool Enqueue(const Ask& a) {
    std::lock_guard<std::mutex> lk(g_mu);
    const bool ok = g_queue.Push(a);
    Log("ask %s %s from the launcher: %s", AskKindName(a.kind), a.id.c_str(), ok ? "queued" : "refused");
    return ok;
}

void Cancel(const std::string& id) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.Cancel(id)) Log("ask %s withdrawn by the launcher", id.c_str());
}

void Request(const Item& item) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_requests.Add(item);
}

std::uint64_t RequestsSeq() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_requests.Seq();
}

std::string RequestsJson() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_requests.Json();
}

void Tick(double now, bool world_up) {
    Open& o = g_open;
    TitleTick(now, world_up);
    if (o.release_at > 0 && now >= o.release_at) {
        runtime_pad_director_press(0);
        o.release_at = 0;
    }
    if (!o.active) {
        if (!world_up) return;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_queue.Empty()) return;
            o.ask = g_queue.Front();
            g_queue.Pop();
        }
        o.active = true;
        o.dialog = 0;
        o.asked_at = now;
        o.test_step = 0;
        o.test_at = now;
    }
    if (!o.dialog) {
        if (now - o.asked_at > 120.0) {  // the menu never came free (a long cutscene, the player in a menu)
            o.active = false;
            Answer(o.ask, "closed");
            return;
        }
        if (!world_up) return;
        BbGameMenu::Pages::SetOnlineQuestion(QuestionEnglish(o.ask), QuestionRussian(o.ask));
        o.dialog = coop::split::AskYesNo(BbGameMenu::Pages::OnlineQuestionText());
        if (o.dialog) {
            o.opened_at = now;
            o.test_at = now;
            Log("%s %s: question open", AskKindName(o.ask.kind), o.ask.id.c_str());
        }
        return;
    }
    const int r = coop::split::QuestionResult(o.dialog);
    if (r == -1) {
        if (const char* t = TestAnswer(); t && now - o.test_at > 1.5 && o.release_at == 0 && o.test_step < 6) {
            const bool yes = t[0] == 'y';
            runtime_pad_director_press(yes || o.test_step % 2 == 1 ? coop::kPadCross : coop::kPadRight);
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
