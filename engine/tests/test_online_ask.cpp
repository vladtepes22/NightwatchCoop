// The launcher's in-game questions and the request file (party/online_ask_rules.h). ninja -C out/gpu party-online-ask-test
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
    // the moved notice: the party alert's title line names the host, then the body
    CHECK(MovedNoticeEnglish("Ann") == "Ann moved the party to the Nightwatch VPN.\nJoining...");
    CHECK(MovedNoticeEnglish("").find("A player moved") == 0);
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
        a = MakeAsk("0123abcd", AskKind::InviteHost);
        a.count = 1;
        CHECK(QuestionEnglish(a).find("bring your 1 guest?") != std::string::npos);
        a.count = 3;
        CHECK(QuestionEnglish(a).find("bring your 3 guests?") != std::string::npos);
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
    }
    std::puts("party-online-ask-test: ok");
    return 0;
}
