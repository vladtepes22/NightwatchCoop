// SPDX-License-Identifier: GPL-3.0-or-later
// B2's peer event ops (gpu/shim/party/party_b2_ops.h): the op a body is, in the order OnLinkEvent has always looked
// for them, and which slot may send it. Build and run: ninja -C out/gpu party-b2-ops-test && out/gpu/party-b2-ops-test.exe
#include "party/party_b2_ops.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace coop::b2ops;

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);             \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)

struct Case {
    const char* body;  // as party_b2.cpp builds it
    Op op;
    Sender sender;
};

int main() {
    // Every body party_b2.cpp sends (the format strings of its Send calls), with its op and who sends it.
    const Case cases[] = {
        {"{\"op\":\"kidnap\",\"event\":12,\"map\":1000000}", Op::Kidnap, Sender::Guest},
        {"{\"op\":\"hostng\",\"ng\":2}", Op::HostNg, Sender::Host},
        {"{\"op\":\"title_req\",\"chalice\":\"1f\"}", Op::TitleReq, Sender::Guest},
        {"{\"op\":\"title_cancel\"}", Op::TitleCancel, Sender::Guest},
        {"{\"op\":\"title_wait\",\"host\":1}", Op::TitleWait, Sender::Host},
        {"{\"op\":\"title_wait\",\"host\":0}", Op::TitleWait, Sender::Host},
        {"{\"op\":\"title_ack\"}", Op::TitleAck, Sender::Host},
        {"{\"op\":\"title_room\",\"room\":\"\"}", Op::TitleRoom, Sender::Host},
        {"{\"op\":\"title_room\",\"room\":\"\",\"wait\":\"boss\"}", Op::TitleRoom, Sender::Host},
        {"{\"op\":\"dest\",\"stage\":1,\"pos\":[1,2,3,4],\"rot\":[1,0,0,0]}", Op::Dest, Sender::Host},
        {"{\"op\":\"record\"}", Op::Record, Sender::Either},
        {"{\"op\":\"dead\",\"map\":1,\"ids\":[1,2]}", Op::Dead, Sender::Either},
        {"{\"op\":\"warp\",\"lamp\":4}", Op::Warp, Sender::Host},
        {"{\"op\":\"away\",\"pos\":[1,2,3]}", Op::Away, Sender::Guest},
        {"{\"op\":\"rejoin\",\"pos\":[1,2,3],\"rest\":5}", Op::RejoinOrRespawn, Sender::Guest},
        {"{\"op\":\"respawn\",\"pos\":[1,2,3]}", Op::RejoinOrRespawn, Sender::Guest},
        {"{\"op\":\"spectating\",\"pos\":[1,2,3]}", Op::Spectating, Sender::Either},
        {"{\"op\":\"appearance\",\"pos\":[1,2,3]}", Op::Appearance, Sender::Either},
        {"{\"op\":\"appearance\",\"pos\":[1,2,3],\"from\":2}", Op::Appearance, Sender::Either},
        {"{\"op\":\"member_revived\",\"pos\":[1,2,3]}", Op::MemberRevived, Sender::Either},
        {"{\"op\":\"host_revived\"}", Op::HostRevived, Sender::Host},
        {"{\"op\":\"member_down\"}", Op::MemberDown, Sender::Guest},
        {"{\"op\":\"arrived\"}", Op::Arrived, Sender::Guest},
    };
    for (const Case& c : cases) {
        const Op op = ClassifyOp(c.body, false);
        if (op != c.op) std::printf("  %s -> %s, expected %s\n", c.body, OpName(op), OpName(c.op));
        CHECK(op == c.op);
        CHECK(SenderOf(op) == c.sender);
        // From the host (slot 0) a guest-only op is refused; from a guest (slot 1..) a host-only op is.
        CHECK(MayCome(op, kHostSlot) == (c.sender != Sender::Guest));
        for (int slot = 1; slot <= 5; ++slot) CHECK(MayCome(op, slot) == (c.sender != Sender::Host));
    }
    // A direct summon is asked before the title ops and is sent both ways.
    CHECK(ClassifyOp("{\"op\":\"dsummon_req\"}", true) == Op::DirectSummon);
    CHECK(MayCome(Op::DirectSummon, kHostSlot) && MayCome(Op::DirectSummon, 2));
    // The old order: the first op in the chain wins whatever else the body names.
    CHECK(ClassifyOp("{\"op\":\"dest\",\"dead\":1}", false) == Op::Dest);
    CHECK(ClassifyOp("{\"op\":\"record\",\"warp\":1}", false) == Op::Record);
    CHECK(ClassifyOp("{\"op\":\"kidnap\",\"hostng\":1}", false) == Op::Kidnap);
    CHECK(ClassifyOp("{\"op\":\"x\",\"hostng\":1,\"title_req\":1}", false) == Op::HostNg);
    CHECK(ClassifyOp("{\"op\":\"x\",\"hostng\":1}", true) == Op::HostNg);  // hostng is before the direct summon
    CHECK(ClassifyOp("{\"op\":\"x\",\"title_req\":1}", true) == Op::DirectSummon);
    // A guest's event cannot be a host-only op, the host's cannot be a guest-only one, however the body is dressed.
    CHECK(!MayCome(ClassifyOp("{\"op\":\"dest\"}", false), 1));
    CHECK(!MayCome(ClassifyOp("{\"op\":\"arrived\"}", false), kHostSlot));
    // Unknown and empty bodies are left to the handlers (they do nothing).
    CHECK(ClassifyOp("", false) == Op::Unknown);
    CHECK(ClassifyOp("{}", false) == Op::Unknown);
    CHECK(ClassifyOp("{\"op\":\"nothing\"}", false) == Op::Unknown);
    CHECK(MayCome(Op::Unknown, kHostSlot) && MayCome(Op::Unknown, 1));
    // Property run: random bodies built from the op words and noise never crash, and the op named is the
    // first word of the chain that the body contains.
    static const char* words[] = {"\"op\":\"kidnap\"", "\"hostng\"", "\"title_req\"", "\"title_cancel\"", "\"title_wait\"",
                                  "\"title_ack\"", "\"title_room\"", "\"dest\"", "\"record\"", "\"dead\"", "\"warp\"",
                                  "\"away\"", "\"rejoin\"", "\"respawn\"", "\"spectating\"", "\"op\":\"appearance\"",
                                  "\"member_revived\"", "\"host_revived\"", "\"member_down\"", "\"arrived\"", "junk", "{", "}",
                                  ":", ",", "\"pos\":[", "\0x"};
    const Op order[] = {Op::Kidnap, Op::HostNg, Op::TitleReq, Op::TitleCancel, Op::TitleWait, Op::TitleAck,
                        Op::TitleRoom, Op::Dest, Op::Record, Op::Dead, Op::Warp, Op::Away, Op::RejoinOrRespawn,
                        Op::RejoinOrRespawn, Op::Spectating, Op::Appearance, Op::MemberRevived, Op::HostRevived,
                        Op::MemberDown, Op::Arrived};
    std::srand(12345);
    int named = 0;
    for (int i = 0; i < 20000; ++i) {
        std::string b;
        int first = 99;
        const int n = std::rand() % 6;
        for (int k = 0; k < n; ++k) {
            const int w = std::rand() % (sizeof words / sizeof words[0]);
            b += words[w];
            if (w < 20 && w < first) first = w;
        }
        const Op op = ClassifyOp(b, false);
        if (first == 99) {
            CHECK(op == Op::Unknown);
        } else {
            CHECK(op == order[first]);
            ++named;
        }
        (void)MayCome(op, 1);
    }
    CHECK(named > 5000);
    if (g_fail) std::printf("party-b2-ops-test: %d FAILED\n", g_fail);
    else std::printf("party-b2-ops-test: all passed\n");
    return g_fail ? 1 : 0;
}
