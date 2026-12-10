// The launcher -> game command file, game side (party/online_commands_rules.h, review T2).
// ninja -C out/gpu party-online-commands-test
#include "party/online_commands_rules.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);   \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

using namespace party::online::commands;

static json::Value Parse(const std::string& text) {
    json::Value v;
    std::string error;
    CHECK(json::parse(text, v, error));
    return v;
}

static std::string Names(const std::vector<json::Value>& list) {
    std::string out;
    for (const auto& c : list) {
        if (!out.empty()) out += ",";
        const auto* name = c.find("name");
        out += json::str(c, "action") + (name && !name->string.empty() ? ":" + name->string : "");
    }
    return out;
}

static std::string File(const char* q, const std::string& cmds) {
    return std::string("{\"v\":2,\"q\":\"") + q + "\",\"cmds\":[" + cmds + "]}";
}

static void InOrderOnce() {
    Cursor c;
    // out of order in the file: applied in seq order
    auto got = Take(Parse(File("0123456789abcdef",
                               "{\"seq\":2,\"action\":\"kick\",\"name\":\"B\"},{\"seq\":1,\"action\":\"kick\",\"name\":\"A\"}")),
                    c);
    CHECK(Names(got) == "kick:A,kick:B");
    CHECK(c.queue == "0123456789abcdef" && c.seq == 2);
    // the launcher sends again what it has no ack for, plus a new one: only the new one
    got = Take(Parse(File("0123456789abcdef",
                          "{\"seq\":1,\"action\":\"kick\",\"name\":\"A\"},{\"seq\":2,\"action\":\"kick\",\"name\":\"B\"},"
                          "{\"seq\":3,\"action\":\"new_code\",\"name\":\"\"}")),
               c);
    CHECK(Names(got) == "new_code" && c.seq == 3);
    // the same file again: nothing
    got = Take(Parse(File("0123456789abcdef", "{\"seq\":3,\"action\":\"new_code\",\"name\":\"\"}")), c);
    CHECK(got.empty() && c.seq == 3);
    // a seq twice in one file: once
    got = Take(Parse(File("0123456789abcdef",
                          "{\"seq\":4,\"action\":\"kick\",\"name\":\"C\"},{\"seq\":4,\"action\":\"kick\",\"name\":\"D\"}")),
               c);
    CHECK(Names(got) == "kick:C" && c.seq == 4);
}

static void NewQueue() {
    Cursor c{"0123456789abcdef", 40};
    // a new launcher run starts at 1
    auto got = Take(Parse(File("fedcba9876543210", "{\"seq\":1,\"action\":\"quit\",\"name\":\"\"}")), c);
    CHECK(Names(got) == "quit" && c.queue == "fedcba9876543210" && c.seq == 1);
}

static void Bad() {
    Cursor c{"0123456789abcdef", 1};
    // a bad queue id: nothing, the cursor stays
    for (const char* q : {"short", "0123456789ABCDEF", "0123456789abcdef0123456789abcdef0", "01234567-9abcdef"}) {
        CHECK(Take(Parse(File(q, "{\"seq\":5,\"action\":\"quit\"}")), c).empty());
        CHECK(c.queue == "0123456789abcdef" && c.seq == 1);
    }
    CHECK(Take(Parse("{\"v\":2,\"cmds\":[{\"seq\":5,\"action\":\"quit\"}]}"), c).empty());
    CHECK(Take(Parse("{\"v\":2,\"q\":\"0123456789abcdef\",\"cmds\":{}}"), c).empty());
    CHECK(Take(Parse("[1,2]"), c).empty());
    // bad entries are skipped, good ones taken
    auto got = Take(Parse(File("0123456789abcdef",
                               "1,\"x\",{\"action\":\"quit\"},{\"seq\":2.5,\"action\":\"quit\"},{\"seq\":-3,\"action\":\"quit\"},"
                               "{\"seq\":\"3\",\"action\":\"quit\"},{\"seq\":9007199254740993,\"action\":\"quit\"},"
                               "{\"seq\":3,\"action\":7},{\"seq\":4},{\"seq\":5,\"action\":\"kick\",\"name\":\"ok\"}")),
                    c);
    CHECK(Names(got) == "kick:ok" && c.seq == 5);
    // at most kMaxCommands per file
    std::string many;
    for (int i = 0; i < 300; ++i) many += (i ? "," : "") + std::string("{\"seq\":") + std::to_string(10 + i) + ",\"action\":\"rejoin\"}";
    got = Take(Parse(File("0123456789abcdef", many)), c);
    CHECK(got.size() == kMaxCommands && c.seq == 10 + kMaxCommands - 1);
}

static void Legacy() {
    Cursor c{"0123456789abcdef", 7};
    auto got = Take(Parse("{\"action\":\"quit\"}"), c);
    CHECK(Names(got) == "quit" && c.seq == 7);  // applied as is; the cursor is untouched
    CHECK(Take(Parse("{\"name\":\"x\"}"), c).empty());
}

static void StatusRoundTrip() {
    Cursor c{"0123456789abcdef", 12};
    auto status = json::Value::make_object();
    status.set("role", "host");
    Ack(status, c);
    const auto text = json::dump(status, -1);
    CHECK(text.find("\"cmd_q\":\"0123456789abcdef\"") != std::string::npos);
    CHECK(text.find("\"cmd_seq\":12") != std::string::npos);  // a whole number, as the launcher reads it (TryGetInt64)
    const auto back = FromStatus(Parse(text));
    CHECK(back.queue == c.queue && back.seq == 12);
    // a relaunched game: the previous process's ack keeps it from applying a command twice
    Cursor next = FromStatus(Parse(text));
    CHECK(Names(Take(Parse(File("0123456789abcdef",
                                "{\"seq\":12,\"action\":\"kick\",\"name\":\"old\"},{\"seq\":13,\"action\":\"kick\",\"name\":\"new\"}")),
                     next)) == "kick:new");
    // no or a bad ack: an empty cursor
    CHECK(FromStatus(Parse("{\"role\":\"host\"}")).queue.empty());
    CHECK(FromStatus(Parse("{\"cmd_q\":\"xyz\",\"cmd_seq\":3}")).queue.empty());
    CHECK(FromStatus(Parse("{\"cmd_q\":\"0123456789abcdef\",\"cmd_seq\":1.5}")).queue.empty());
    CHECK(FromStatus(Parse("{\"cmd_q\":\"\",\"cmd_seq\":0}")).queue.empty());
}

int main() {
    InOrderOnce();
    NewQueue();
    Bad();
    Legacy();
    StatusRoundTrip();
    std::puts("PASS: online commands: seq order, once, re-sent seq skipped, new queue, bad entries, legacy, ack round trip");
    return 0;
}
