// SPDX-License-Identifier: GPL-3.0-or-later
// B2's peer events (party_b2.cpp OnLinkEvent): which op a body is, and which slot may send it. Pure (no game, no
// link), unit-tested in tests/test_party_b2_ops.cpp.
//
// The op is found by looking for `"dest"`-style substrings in a fixed order (ClassifyOp); OnLinkEvent switches on the
// result. The handler for each op ran on both roles: most only make sense one way (a guest tells the host it arrived;
// the host tells guests where it stands), and only `kidnap` and `hostng` checked that. The sender table makes it a rule
// that holds for the next op added. A body that fits no op is Unknown and nothing happens, as before.
#pragma once

#include <string>

namespace coop::b2ops {

enum class Op {
    Unknown,
    Kidnap,
    HostNg,
    DirectSummon,
    TitleReq,
    TitleCancel,
    TitleWait,
    TitleAck,
    TitleRoom,
    Dest,
    Record,
    Dead,
    Warp,
    Away,
    RejoinOrRespawn,
    Spectating,
    Appearance,
    MemberRevived,
    HostRevived,
    MemberDown,
    Arrived,
};

enum class Sender { Guest, Host, Either };

// The link's slot of the host (party_link.h kHostSlot). OnLinkEvent's from_slot is the link's own: on the host the
// guest that sent the event (1..), on a guest always the host (0). It is not the game session's role, which can be
// "host" in a guest's own world.
constexpr int kHostSlot = 0;

inline bool Has(const std::string& body, const char* needle) { return body.find(needle) != std::string::npos; }

// `direct_summon`: party_dsummon's KindOf(body) is not None (it is asked before the title ops).
inline Op ClassifyOp(const std::string& body, bool direct_summon) {
    if (Has(body, "\"op\":\"kidnap\"")) return Op::Kidnap;
    if (Has(body, "\"hostng\"")) return Op::HostNg;
    if (direct_summon) return Op::DirectSummon;
    if (Has(body, "\"title_req\"")) return Op::TitleReq;
    if (Has(body, "\"title_cancel\"")) return Op::TitleCancel;
    if (Has(body, "\"title_wait\"")) return Op::TitleWait;
    if (Has(body, "\"title_ack\"")) return Op::TitleAck;
    if (Has(body, "\"title_room\"")) return Op::TitleRoom;
    if (Has(body, "\"dest\"")) return Op::Dest;
    if (Has(body, "\"record\"")) return Op::Record;
    if (Has(body, "\"dead\"")) return Op::Dead;
    if (Has(body, "\"warp\"")) return Op::Warp;
    if (Has(body, "\"away\"")) return Op::Away;
    if (Has(body, "\"rejoin\"") || Has(body, "\"respawn\"")) return Op::RejoinOrRespawn;
    if (Has(body, "\"spectating\"")) return Op::Spectating;
    if (Has(body, "\"op\":\"appearance\"")) return Op::Appearance;
    if (Has(body, "\"member_revived\"")) return Op::MemberRevived;
    if (Has(body, "\"host_revived\"")) return Op::HostRevived;
    if (Has(body, "\"member_down\"")) return Op::MemberDown;
    if (Has(body, "\"arrived\"")) return Op::Arrived;
    return Op::Unknown;
}

// Who sends it. From the senders in party_b2.cpp: a guest sends to slot 0 (the host); the host broadcasts (-1) or
// answers a slot. Either: sent by both (the host forwards a guest's appearance / revive to the others).
inline Sender SenderOf(Op op) {
    switch (op) {
    case Op::Kidnap:
    case Op::TitleReq:
    case Op::TitleCancel:
    case Op::Away:
    case Op::RejoinOrRespawn:
    case Op::MemberDown:
    case Op::Arrived:
        return Sender::Guest;
    case Op::HostNg:
    case Op::TitleWait:
    case Op::TitleAck:
    case Op::TitleRoom:
    case Op::Dest:
    case Op::Warp:
    case Op::HostRevived:
        return Sender::Host;
    case Op::DirectSummon:
    case Op::Record:
    case Op::Dead:
    case Op::Spectating:
    case Op::Appearance:
    case Op::MemberRevived:
    case Op::Unknown:
        return Sender::Either;
    }
    return Sender::Either;
}

// May an event from `from_slot` carry this op? A guest-only op never comes from the host (slot 0), a host-only op
// never from a guest (slot 1..). The slot is the link's, not the sender's word.
inline bool MayCome(Op op, int from_slot) {
    switch (SenderOf(op)) {
    case Sender::Guest: return from_slot != kHostSlot;
    case Sender::Host: return from_slot == kHostSlot;
    case Sender::Either: return true;
    }
    return true;
}

inline const char* OpName(Op op) {
    switch (op) {
    case Op::Unknown: return "unknown";
    case Op::Kidnap: return "kidnap";
    case Op::HostNg: return "hostng";
    case Op::DirectSummon: return "direct summon";
    case Op::TitleReq: return "title_req";
    case Op::TitleCancel: return "title_cancel";
    case Op::TitleWait: return "title_wait";
    case Op::TitleAck: return "title_ack";
    case Op::TitleRoom: return "title_room";
    case Op::Dest: return "dest";
    case Op::Record: return "record";
    case Op::Dead: return "dead";
    case Op::Warp: return "warp";
    case Op::Away: return "away";
    case Op::RejoinOrRespawn: return "rejoin/respawn";
    case Op::Spectating: return "spectating";
    case Op::Appearance: return "appearance";
    case Op::MemberRevived: return "member_revived";
    case Op::HostRevived: return "host_revived";
    case Op::MemberDown: return "member_down";
    case Op::Arrived: return "arrived";
    }
    return "?";
}

}  // namespace coop::b2ops
