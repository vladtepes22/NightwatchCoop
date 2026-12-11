// The launcher's in-game questions and the request file (party/online_ask_rules.h). ninja -C out/gpu party-online-ask-test
#include "party/online_ask.h"
#include "party/online_ask_rules.h"
#include "party/online_friends.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);   \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

using namespace party::online;

static Ask MakeAsk(const char* id, AskKind k, const char* who = "Ann") {
    Ask a;
    a.id = id;
    a.kind = k;
    a.who = who;
    return a;
}

int main() {
    // kinds round-trip; unknown refused
    for (AskKind k : {AskKind::MoveHost, AskKind::MoveMember, AskKind::Invite, AskKind::InviteHost, AskKind::ComeAlong,
                      AskKind::Unreachable, AskKind::Moved, AskKind::NoTraffic, AskKind::Drops})
        CHECK(ParseAskKind(AskKindName(k)) == k);
    // the moved question (a guest that asked plays alone; the host said yes): join now, YES first
    {
        const Ask m = MakeAsk("0123abcd", AskKind::Moved);
        CHECK(QuestionEnglish(m).find("Ann is moving the party to the Nightwatch VPN, as you asked.\nJoin now?") == 0);
        CHECK(QuestionEnglish(m).find("NO: keep playing alone.") != std::string::npos);
        CHECK(!QuestionRussian(m).empty() && QuestionRussian(m).find("Ann") == 0);
        CHECK(!NoFirst(AskKind::Moved));
    }
    CHECK(ParseAskKind("rm -rf") == AskKind::None);
    // ids: 8..32 lowercase hex only (they are echoed into a file)
    CHECK(ValidId("0123abcd"));
    CHECK(ValidId("0123456789abcdef0123456789abcdef"));
    CHECK(!ValidId("0123abc"));
    CHECK(!ValidId("0123456789abcdef0123456789abcdef0"));
    CHECK(!ValidId("0123ABCD"));
    CHECK(!ValidId("0123abc\""));
    // names: control characters dropped, cut on a UTF-8 boundary, empty -> "A player"
    CHECK(CleanName("An\nn\x1b") == "Ann");
    CHECK(CleanName("") == "A player");
    CHECK(CleanName("\x01\x02") == "A player");
    {
        std::string longname;
        for (int i = 0; i < 20; ++i) longname += "\xD0\x96";  // 40 bytes of Cyrillic
        const std::string c = CleanName(longname);
        CHECK(c.size() <= 24 && c.size() % 2 == 0);
    }
    // texts: every kind names the player and the shared VPN name where it is about the VPN
    {
        // F2 rows 9 / 11 (asked by the game itself): the host named, the VPN offered, NO keeps the session
        Ask sig = MakeAsk("0123abcd", AskKind::NoTraffic, "Host1");
        CHECK(QuestionEnglish(sig).find("Connected to Host1, but the game's data does not get through.") == 0);
        CHECK(QuestionEnglish(sig).find("ask Host1 to switch?") != std::string::npos);
        CHECK(QuestionEnglish(sig).find("NO: keep trying.") != std::string::npos);
        sig.kind = AskKind::Drops;
        CHECK(QuestionEnglish(sig).find("The connection keeps dropping.\nMove to the Nightwatch VPN? Host1 is asked to switch.") == 0);
        sig.install = true;
        CHECK(QuestionEnglish(sig).find("This installs the Nightwatch VPN first.") != std::string::npos);
        CHECK(!QuestionRussian(sig).empty() && QuestionRussian(sig).find("Host1") != std::string::npos);
        CHECK(ParseAskKind("no_traffic") == AskKind::NoTraffic && ParseAskKind("drops") == AskKind::Drops);
        Ask a = MakeAsk("0123abcd", AskKind::MoveHost);
        CHECK(QuestionEnglish(a).find("Ann can't reach your party.") == 0);
        CHECK(QuestionEnglish(a).find("the Nightwatch VPN") != std::string::npos);
        CHECK(QuestionEnglish(a).find("This installs") == std::string::npos);
        a.install = true;
        CHECK(QuestionEnglish(a).find("This installs the Nightwatch VPN first.") != std::string::npos);
        CHECK(!QuestionRussian(a).empty());
        a = MakeAsk("0123abcd", AskKind::Invite);
        CHECK(QuestionEnglish(a).find("Ann invites you to their party.") == 0);
        a.target = "Bob";
        CHECK(QuestionEnglish(a).find("Leave Bob's party and join Ann?") != std::string::npos);
        // a guest's invite to its host's party (user, 11 Dec 2026): both names, who = the host, via = the guest
        a = MakeAsk("0123abcd", AskKind::Invite, "Hanna");
        a.via = "Gus";
        CHECK(QuestionEnglish(a).find("Gus invites you to Hanna's party.\nYES: join (the game restarts).") == 0);
        a.target = "Bob";
        CHECK(QuestionEnglish(a).find("Gus invites you to Hanna's party.\nLeave Bob's party and join Hanna?") == 0);
        CHECK(QuestionRussian(a).find("Gus приглашает вас в группу Hanna.") == 0);
        CHECK(QuestionRussian(a).find("Bob") != std::string::npos);
        a.via = "\x01";  // a via that cleans to nothing still names someone
        CHECK(QuestionEnglish(a).find("A player invites you to Hanna's party.") == 0);
        a = MakeAsk("0123abcd", AskKind::InviteHost);
        a.count = 1;
        CHECK(QuestionEnglish(a).find("bring your 1 guest?") != std::string::npos);
        a.count = 3;
        CHECK(QuestionEnglish(a).find("bring your 3 guests?") != std::string::npos);
        a.via = "Gus";
        CHECK(QuestionEnglish(a).find("Gus invites you to Ann's party.\nJoin and bring your 3 guests? Each guest is asked.") == 0);
        CHECK(QuestionRussian(a).find("Gus приглашает вас в группу Ann.") == 0 && QuestionRussian(a).find("(3)") != std::string::npos);
        CHECK(NoFirst(AskKind::Invite) && NoFirst(AskKind::InviteHost));  // still NO first: YES restarts the game
        a = MakeAsk("0123abcd", AskKind::ComeAlong);
        a.target = "Cid";
        CHECK(QuestionEnglish(a).find("Ann is moving to Cid's party.") == 0);
        for (AskKind k : {AskKind::MoveHost, AskKind::MoveMember, AskKind::Invite, AskKind::InviteHost, AskKind::ComeAlong,
                          AskKind::Unreachable}) {
            Ask b = MakeAsk("0123abcd", k, "A_long_player_name_12345");
            b.target = "Another_long_name_123456";
            b.install = true;
            b.count = 3;
            CHECK(QuestionEnglish(b).size() < 255);  // the run-time text buffer (DynamicCapacity 256)
            CHECK(QuestionRussian(b).size() < 2 * 255);
            if (k == AskKind::Invite || k == AskKind::InviteHost) {
                b.via = "Third_long_player_name_1";  // three long names in a guest's invite still fit
                CHECK(QuestionEnglish(b).size() < 255);
                CHECK(QuestionRussian(b).size() < 2 * 255);
            }
        }
        CHECK(QuestionEnglish(MakeAsk("0123abcd", AskKind::None)).empty());
    }
    // queue: bad id / kind refused, repeats ignored, a newer invite replaces an older one, cap
    {
        AskQueue q;
        CHECK(!q.Push(MakeAsk("bad", AskKind::Invite)));
        CHECK(!q.Push(MakeAsk("0123abcd", AskKind::None)));
        CHECK(q.Push(MakeAsk("00000001", AskKind::MoveMember)));
        CHECK(!q.Push(MakeAsk("00000001", AskKind::MoveMember)));
        CHECK(q.Push(MakeAsk("00000002", AskKind::Invite, "Ann")));
        CHECK(q.Push(MakeAsk("00000003", AskKind::Invite, "Bob")));
        CHECK(q.Size() == 2 && q.Front().id == "00000001");
        q.Pop();
        CHECK(q.Front().who == "Bob");
        CHECK(q.Cancel("00000003") && q.Empty());
        CHECK(!q.Cancel("00000003"));
        for (int i = 0; i < 12; ++i) {
            char id[16];
            std::snprintf(id, sizeof id, "%08x", 100 + i);
            q.Push(MakeAsk(id, AskKind::MoveMember));
        }
        CHECK(q.Size() == AskQueue::kMaxQueued);
    }
    // request file: escaped, newest kept
    {
        Requests r;
        CHECK(r.Json() == "{\"v\":1,\"seq\":0,\"items\":[]}");
        Item it;
        it.id = "0123abcd";
        it.type = "answer";
        it.kind = "invite";
        it.answer = "yes";
        r.Add(it);
        CHECK(r.Json() == "{\"v\":1,\"seq\":1,\"items\":[{\"id\":\"0123abcd\",\"type\":\"answer\",\"kind\":\"invite\",\"answer\":\"yes\"}]}");
        Item q;
        q.id = "a\"b\\c\n";
        q.type = "invite";
        q.to = "k";
        r.Add(q);
        CHECK(r.Json().find("\"id\":\"a\\\"b\\\\c\\u000a\"") != std::string::npos);
        for (int i = 0; i < 40; ++i) r.Add(it);
        CHECK(r.Seq() == 42);
        CHECK(r.Json().find("a\\\"b") == std::string::npos);  // pushed out
        Item sig;  // F2 row 10: a signal for the launcher, no answer field
        sig.id = "89abcdef";
        sig.type = "signal";
        sig.kind = "peer_lost";
        r.Add(sig);
        CHECK(r.Json().find("{\"id\":\"89abcdef\",\"type\":\"signal\",\"kind\":\"peer_lost\"}") != std::string::npos);
    }
    // NO first for every question that restarts a game or moves the party (friends-review S2 / UX 8)
    for (AskKind k : {AskKind::MoveHost, AskKind::MoveMember, AskKind::Invite, AskKind::InviteHost, AskKind::ComeAlong,
                      AskKind::NoTraffic, AskKind::Drops})
        CHECK(NoFirst(k));
    // the swapped dialog's result (1 = the first button shown) back to 1 YES / 2 NO
    CHECK(ResultOf(1, true) == 2 && ResultOf(2, true) == 1 && ResultOf(1, false) == 1 && ResultOf(2, false) == 2);
    CHECK(ResultOf(-1, true) == -1 && ResultOf(0, true) == 0 && ResultOf(7, true) == 7);
    // an answer in the first second is a press meant for the game: the box closes, the question comes back later, a few times
    CHECK(IgnoreAnswer(0.0, 0) && IgnoreAnswer(0.99, kMaxStrays - 1) && !IgnoreAnswer(1.0, 0) && !IgnoreAnswer(0.5, kMaxStrays));
    CHECK(kStrayBackS > kInputIgnoreS);
    // the test aid's presses: Cross on the first button; Right, then Cross on the second
    CHECK(TestPressIsCross(true, false, 0) && TestPressIsCross(false, true, 0));          // YES first / NO first: Cross
    CHECK(!TestPressIsCross(true, true, 0) && TestPressIsCross(true, true, 1));           // YES with NO first: Right, Cross
    CHECK(!TestPressIsCross(false, false, 0) && TestPressIsCross(false, false, 1));       // NO with YES first: Right, Cross
    // B10: every question, the host's move question too, interrupts play at once, only not where it could get the player
    // killed or lost; it waits for that moment instead
    {
        PlayView v;
        v.world_up = true;
        CHECK(NotNowReason(v) == nullptr);
        PlayView w = v;
        w.loading = true;
        CHECK(std::string(NotNowReason(w)) == "loading");
        w = v;
        w.since_load_s = kLoadCalmS - 0.1;  // the world is up but the loading screen may still be on
        CHECK(std::string(NotNowReason(w)) == "loading");
        w.since_load_s = kLoadCalmS;
        CHECK(NotNowReason(w) == nullptr);
        w = v;
        w.alive = false;
        CHECK(std::string(NotNowReason(w)) == "dead");
        w = v;
        w.spectating = true;
        CHECK(std::string(NotNowReason(w)) == "dead");
        w = v;
        w.cutscene = true;
        CHECK(std::string(NotNowReason(w)) == "cutscene");
        w = v;
        w.boss_fight = true;
        CHECK(std::string(NotNowReason(w)) == "boss fight");
        w = v;
        w.travelling = true;
        CHECK(std::string(NotNowReason(w)) == "travelling");
        w = v;
        w.since_hurt_s = kHurtCalmS - 0.1;
        CHECK(std::string(NotNowReason(w)) == "in a fight");
        w.since_hurt_s = kHurtCalmS;
        CHECK(NotNowReason(w) == nullptr);
        w = v;
        w.menu = true;
        CHECK(std::string(NotNowReason(w)) == "in a menu");
        w = v;
        w.dialog = true;
        CHECK(std::string(NotNowReason(w)) == "another dialog");
        CHECK(MaxWaitS(AskKind::MoveHost) == 300.0 && MaxWaitS(AskKind::Invite) == 120.0);
        CHECK(WaitingNoticeEnglish(MakeAsk("00000024", AskKind::MoveHost, "Eve")) ==
              "Eve can't reach your party: the question comes when you are out of danger");
        // through the game's queue functions: MoveHost queues like the rest; a withdrawn one leaves the queue, or is
        // marked for the question already taken out of it
        CHECK(Enqueue(MakeAsk("00000021", AskKind::MoveHost, "Dee")));
        Ask q;
        CHECK(PopAsk(&q) && q.kind == AskKind::MoveHost && q.who == "Dee");
        CHECK(Enqueue(MakeAsk("00000022", AskKind::MoveHost)));
        Cancel("00000022");
        CHECK(!PopAsk(&q) && !TakeCancelled("00000022"));
        Cancel("00000021");
        CHECK(!TakeCancelled("00000020") && TakeCancelled("00000021") && !TakeCancelled("00000021"));
        CHECK(Enqueue(MakeAsk("00000023", AskKind::Moved)) && PopAsk(&q) && q.kind == AskKind::Moved);
        CHECK(!Enqueue(MakeAsk("bad", AskKind::MoveHost)));
    }
    // the title (T1): the VPN question only while the launcher says the host is live; else "isn't hosting"
    {
        CHECK(TitleNotHostingEnglish("Ann").find("Can't reach Ann.\nThey aren't hosting right now, or the party code is old") == 0);
        CHECK(TitleNotHostingEnglish("Ann").find("VPN") == std::string::npos);
        CHECK(TitleNotHostingEnglish("").find("Can't reach the host.") == 0 && !TitleNotHostingRussian("").empty());
        TitleQuestion t;
        CHECK(t.Feed(false, HostWord::Unknown, 0, false).text == TitleText::Game);  // not waiting (or not long) for the link
        TitleStep st = t.Feed(true, HostWord::Unknown, 0, false);  // armed (waiting, or waited in vain); no word from the launcher
        CHECK(st.text == TitleText::NotHosting && !st.holds && !st.answer);
        st = t.Feed(true, HostWord::Gone, 1, false);  // OK = try again: not a YES, nothing held
        CHECK(st.text == TitleText::NotHosting && !st.holds && !st.answer);
        st = t.Feed(true, HostWord::Live, 1, false);  // the hello came: the VPN question, a retry from here is YES
        CHECK(st.text == TitleText::CantReach && st.holds && !st.answer);
        st = t.Feed(true, HostWord::Live, 2, false);
        CHECK(st.text == TitleText::CantReach && st.holds && st.answer && std::string(st.answer) == "yes");
        st = t.Feed(true, HostWord::Live, 2, false);
        CHECK(st.holds && !st.answer);                // once
        st = t.Feed(true, HostWord::Gone, 2, false);  // the launcher can't move the party: released
        CHECK(st.text == TitleText::NotHosting && !st.holds && !st.answer);
        st = t.Feed(true, HostWord::Live, 2, false);  // live again: asked again
        CHECK(st.text == TitleText::CantReach && !st.answer);
        st = t.Feed(true, HostWord::Live, 3, false);
        CHECK(st.answer && std::string(st.answer) == "yes");
        st = t.Feed(false, HostWord::Live, 3, false);  // the link is up: the game's texts, nothing held
        CHECK(st.text == TitleText::Game && !st.holds);
        TitleQuestion n;  // CANCEL: offline, the world comes up: "no", then the game's own texts for good
        CHECK(n.Feed(true, HostWord::Live, 0, false).text == TitleText::CantReach);
        st = n.Feed(true, HostWord::Live, 0, true);
        CHECK(st.text == TitleText::Game && !st.holds && st.answer && std::string(st.answer) == "no");
        st = n.Feed(true, HostWord::Live, 5, false);
        CHECK(st.text == TitleText::Game && !st.holds && !st.answer);
    }
    // reach words for the launcher
    CHECK(std::string(ReachWord(false, true, true, false)).empty());
    CHECK(std::string(ReachWord(true, true, false, true)) == "open");
    CHECK(std::string(ReachWord(true, false, false, false)) == "blocked");
    CHECK(std::string(ReachWord(true, false, true, true)) == "hard");
    CHECK(std::string(ReachWord(true, false, true, false)) == "cone");
    // the launcher's friends list for the in-game page
    {
        std::vector<Friend> f;
        CHECK(!ParseFriends("not json", &f));
        CHECK(!ParseFriends("{\"v\":1}", &f));
        const std::string good = "0123456789abcdef0123456789abcdef";
        const std::string text = "{\"v\":1,\"friends\":["
                                 "{\"id\":\"" + good + "\",\"name\":\"Ann\\u0007\",\"state\":\"hosting\",\"line\":\"Old Town - 2/4\",\"can_invite\":true},"
                                 "{\"id\":\"0123\",\"name\":\"Short id\",\"state\":\"online\"},"
                                 "{\"id\":\"" + good + "\",\"name\":\"Bad state\",\"state\":\"admin\"},"
                                 "{\"id\":\"0123456789ABCDEF0123456789ABCDEF\",\"name\":\"Upper\",\"state\":\"online\"},"
                                 "{\"id\":\"" + good + "\",\"name\":\"\",\"state\":\"offline\",\"can_invite\":\"yes\"}]}";
        CHECK(ParseFriends(text, &f));
        CHECK(f.size() == 2);
        CHECK(f[0].name == "Ann" && f[0].state == "hosting" && f[0].line == "Old Town - 2/4" && f[0].can_invite);
        CHECK(f[1].name == "A player" && f[1].state == "offline" && !f[1].can_invite);
        std::string many = "{\"friends\":[";
        for (int i = 0; i < 80; ++i) many += std::string(i ? "," : "") + "{\"id\":\"" + good + "\",\"name\":\"x\",\"state\":\"online\"}";
        CHECK(ParseFriends(many + "]}", &f) && f.size() == kMaxFriends);
        // the launcher decides Invite (a guest's too): "restart" and "why" read strictly, an unknown why dropped
        const std::string guest = "{\"v\":1,\"friends\":["
                                  "{\"id\":\"" + good + "\",\"name\":\"Ann\",\"state\":\"online\",\"line\":\"In the launcher\",\"can_invite\":true,\"restart\":true},"
                                  "{\"id\":\"" + good + "\",\"name\":\"Bea\",\"state\":\"online\",\"line\":\"\",\"can_invite\":false,\"why\":\"pasted\"},"
                                  "{\"id\":\"" + good + "\",\"name\":\"Cid\",\"state\":\"online\",\"line\":\"x\",\"can_invite\":false,\"why\":\"rm -rf\",\"restart\":\"yes\"},"
                                  "{\"id\":\"" + good + "\",\"name\":\"Dee\",\"state\":\"offline\",\"line\":\"Offline\",\"can_invite\":true,\"why\":\"route\"},"
                                  "{\"id\":\"" + good + "\",\"name\":\"Eve\",\"state\":\"in_party\",\"line\":\"with Ann\",\"can_invite\":true}]}";
        CHECK(ParseFriends(guest, &f) && f.size() == 5);
        CHECK(f[0].restart && f[0].why.empty() && Invitable(f[0]));
        CHECK(!f[1].restart && f[1].why == "pasted" && !Invitable(f[1]));
        CHECK(!f[2].restart && f[2].why.empty());
        CHECK(!Invitable(f[3]));  // offline: never, whatever the launcher says
        CHECK(Invitable(f[4]));   // the launcher's word (a host may invite a friend the launcher lets it)
        CHECK(FriendHelp(f[0], false) == "In the launcher. Press: host and invite (restarts)");
        CHECK(FriendHelp(f[0], true).find("In the launcher. ") == 0 && FriendHelp(f[0], true).size() > 17);
        // one press (the Settings book asks Yes / No; the game's own list says "Press again to confirm"): never "twice"
        for (const Friend& x : f)
            CHECK(FriendHelp(x, false).find("twice") == std::string::npos && FriendHelp(x, true).find("дважды") == std::string::npos);
        CHECK(FriendHelp(f[1], false) == "Only the host can invite: you joined with a pasted code");
        CHECK(!FriendHelp(f[1], true).empty());
        CHECK(FriendHelp(f[2], false) == "x");          // off without a known reason: the line alone
        CHECK(FriendHelp(f[3], false) == "Offline");    // offline: no invite text, no reason
        CHECK(FriendHelp(f[4], false) == "with Ann. Press: invite");
        Friend plain;
        plain.id = good;
        plain.state = "online";
        plain.can_invite = true;
        CHECK(FriendHelp(plain, false) == "Press: invite to the party");
        plain.restart = true;
        CHECK(FriendHelp(plain, false) == "Press: host a party and invite (the game restarts)");
        plain.can_invite = false;
        plain.restart = false;
        for (const char* why : {"route", "host_only", "reconnecting", "no_coop", "no_code"}) {
            plain.why = why;
            CHECK(!FriendHelp(plain, false).empty() && !FriendHelp(plain, true).empty());
            CHECK(FriendHelp(plain, false).size() <= 110);  // the page's help length (MaxHelpLength)
        }
    }
    std::puts("party-online-ask-test: ok");
    return 0;
}
