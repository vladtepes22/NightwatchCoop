// Review fixes of 10 Dec (friends-review.md S3, S5, socket Origin / ban before login, cheap lockouts).

import { describe, it, expect } from "vitest";
import { env } from "cloudflare:workers";
import { evictDurableObject } from "cloudflare:test";
import worker from "../src/index.js";
import { addrKeys, parseV6, isLoopback } from "../src/ip.js";
import {
  hub, mboxStub, raw, post, call, register, registered, newIdentity, presence, mboxSocket, ownerBody, lobbyRow, note, blob,
  Sock, freshIp, b64uEncode, b64uExact, randomBytes, makeFriends, statusFrame, C, oneHubLife,
} from "./helpers.js";

const MIN = 60_000;
const HOUR = 3_600_000;
const DAY = 86_400_000;
const newMbox = () => randomBytes(16);
const put = (mbox, ip, extra = {}) => post("/v1/mbox/put", { mbox: b64uEncode(mbox), to: "host", blob: blob(), ...extra }, ip);
const hello = async (ident, mbox) => post("/v1/mbox/hello", await ownerBody(ident, mbox, { blob: blob() }), ident.ip);
let net = 0;
// A fresh IPv6 /48 per call; v6(n, a, b) = an address in its /56 number a, /64 number b.
const v6net = () => {
  net++;
  return (sub56, sub64 = 0, host = 1) => `2001:db8:${net.toString(16)}:${((sub56 << 8) | sub64).toString(16)}::${host.toString(16)}`;
};

// The hub answers each guest frame of an ask with exactly one of two things: the guest's own ask_end (refused, with
// its code) or the frame passed on to the host (accepted). Waits for whichever comes for this ask id, not for a fixed
// time in which a refusal might be late. Returns "passed" or the refusal's code, so a test names every outcome.
const verdict = async (guestSock, hostSock, passed, ask, ms = 5000) => {
  const end = Date.now() + ms;
  for (;;) {
    const i = guestSock.queue.findIndex((m) => m.type === "ask_end" && m.ask === ask);
    if (i >= 0) return guestSock.queue.splice(i, 1)[0].code;
    const j = hostSock.queue.findIndex((m) => m.type === passed && m.ask === ask);
    if (j >= 0) {
      hostSock.queue.splice(j, 1);
      return "passed";
    }
    if (Date.now() >= end) throw new Error("no verdict from the hub");
    await guestSock.wait(end);
  }
};

describe("address keys (S5)", () => {
  it("groups IPv6 by /64 for rates and /56 for sources; IPv4 by the address", () => {
    expect(addrKeys("203.0.113.7")).toEqual({ rate: "203.0.113.7", src: "203.0.113.7" });
    expect(addrKeys("2001:db8:1:2a05::1")).toEqual({ rate: "2001:db8:1:2a05::/64", src: "2001:db8:1:2a00::/56" });
    expect(addrKeys("2001:DB8:1:2A05:aaaa:bbbb:cccc:dddd").rate).toBe("2001:db8:1:2a05::/64");
    expect(addrKeys("2001:db8:1:2a05:0:0:0:1").src).toBe(addrKeys("2001:db8:1:2aff::9").src);
    expect(addrKeys("2001:db8:1:2b05::1").src).not.toBe(addrKeys("2001:db8:1:2a05::1").src);
    expect(addrKeys("::ffff:198.51.100.4")).toEqual({ rate: "198.51.100.4", src: "198.51.100.4" });
    expect(addrKeys("::1").rate).toBe("0:0:0:0::/64");
    expect(addrKeys("local")).toEqual({ rate: "local", src: "local" });
    for (const bad of ["1::2::3", "12345::", "1:2:3:4:5:6:7:8:9", "g::1", "1.2.3.256", ""]) {
      expect(parseV6(bad)).toBeNull();
    }
    expect(parseV6("1:2:3:4:5:6:7:8")).toEqual([1, 2, 3, 4, 5, 6, 7, 8]);
    expect(parseV6("::")).toEqual([0, 0, 0, 0, 0, 0, 0, 0]);
    for (const lo of ["127.0.0.1", "127.5.0.9", "::1", "::ffff:127.0.0.1", "local"]) expect(isLoopback(lo)).toBe(true);
    for (const pub of ["203.0.113.7", "2001:db8::1", "::ffff:198.51.100.4"]) expect(isLoopback(pub)).toBe(false);
  });

  it("presence sockets: 8 per /64, whatever the interface ids", async () => {
    const at = v6net();
    const socks = [];
    for (let i = 0; i < 8; i++) {
      const s = await Sock.open("/v1/ws/presence", at(1, 1, i + 1));
      expect(s.status).toBe(101);
      socks.push(s);
    }
    expect((await Sock.open("/v1/ws/presence", at(1, 1, 99))).status).toBe(429);
    const other = await Sock.open("/v1/ws/presence", at(1, 2, 1)); // the next /64
    expect(other.status).toBe(101);
    for (const s of [...socks, other]) s.close();
  });

  it("new identities: 5 a day per /56, across its /64s", async () => {
    const at = v6net();
    for (let i = 0; i < 5; i++) await register(await newIdentity(at(3, i)));
    const sixth = await newIdentity(at(3, 200));
    const r = await call(sixth, "/v1/id/register", { dh_pub: b64uEncode(sixth.dh.pub), dh_sig: b64uEncode(sixth.dhSig) });
    expect(r.json.error).toBe("register_limit");
    await register(await newIdentity(at(4, 0))); // another /56 of the same /48
  });

  it("new identities: a global ceiling of 2000 a UTC day; known keys still answer", async () => {
    const known = await registered();
    await hub().testHook("regCount", 1999);
    try {
      await registered(); // the 2000th
      const late = await newIdentity();
      const r = await call(late, "/v1/id/register", { dh_pub: b64uEncode(late.dh.pub), dh_sig: b64uEncode(late.dhSig) });
      expect([r.status, r.json.error]).toEqual([429, "register_limit"]);
      const again = await call(known, "/v1/id/register", { dh_pub: b64uEncode(known.dh.pub), dh_sig: b64uEncode(known.dhSig) });
      expect([again.status, again.json.existing]).toEqual([200, true]);
      // the next UTC day opens again
      await hub().testHook("clock", DAY);
      await registered();
    } finally {
      await hub().testHook("clock", 0);
      await hub().testHook("regCount", null);
    }
  });

  it("the Worker's rate key is the /64", async () => {
    const seen = [];
    const fake = { limit: async ({ key }) => (seen.push(key), { success: true }) };
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    const e = { ...env, RL_IP: fake, RL_ANON: fake };
    await worker.fetch(new Request("https://api.test/v1/lobby", { headers: { "NW-Dev-IP": "2001:db8:77:1::5" } }), e, ctx);
    await worker.fetch(new Request("https://api.test/v1/lobby", { headers: { "NW-Dev-IP": "2001:db8:77:1:ffff::9" } }), e, ctx);
    expect(new Set(seen)).toEqual(new Set(["2001:db8:77:1::/64"]));
  });
});

describe("join statistics without a row per call (S5)", () => {
  it("counts in memory and writes at most once a minute per outcome; reads and new days flush", async () => {
    const before = await hub().devCounters();
    for (let i = 0; i < 12; i++) expect((await post("/v1/stats/join", { outcome: "member_relay" }, freshIp())).status).toBe(200);
    const mid = await hub().devCounters();
    expect(mid.join_writes - before.join_writes).toBeLessThanOrEqual(1); // the first may write at once, the rest wait
    const s = await hub().stats(); // a read flushes
    expect(s.days.at(-1).joins.member_relay).toBeGreaterThanOrEqual(12);
    const rows = await hub().testHook("sql", "SELECT COUNT(*) AS n FROM joinstats WHERE outcome = 'member_relay'");
    expect(rows[0].n).toBe(1); // one row per day and outcome
  });

  it("past the global cap the Worker answers 429 before the Hub", async () => {
    let calls = 0;
    const full = { limit: async ({ key }) => (calls++, { success: key !== "join" }) };
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    const before = (await hub().devCounters()).rpc;
    const req = new Request("https://api.test/v1/stats/join", {
      method: "POST",
      headers: { "content-type": "application/json", "NW-Dev-IP": freshIp() },
      body: JSON.stringify({ outcome: "vpn" }),
    });
    const r = await worker.fetch(req, { ...env, NW_DEV: "0", RL_IP: full, RL_ANON: full, RL_GLOBAL: full }, ctx);
    expect(r.status).toBe(429);
    expect(calls).toBe(3);
    expect((await hub().devCounters()).rpc - before).toBe(0); // the Hub never saw it
  });
});

describe("sockets: Origin and no ban before login", () => {
  it("refuses an upgrade that carries an Origin header (a browser page), before any object", async () => {
    for (const path of ["/v1/ws/presence", "/v1/ws/mbox"]) {
      const s = await Sock.open(path, freshIp(), { Origin: "https://evil.example", "NW-Mbox": b64uEncode(newMbox()) });
      expect([s.status, s.json?.error]).toEqual([403, "origin_refused"]);
    }
    const ok = await Sock.open("/v1/ws/presence", freshIp());
    expect(ok.status).toBe(101);
    ok.close();
  });

  it("a bad frame before login closes that socket only; the address is not banned", async () => {
    const ip = freshIp();
    const s = await Sock.open("/v1/ws/presence", ip);
    await s.next("challenge");
    s.sendRaw("x".repeat(17 * 1024));
    expect((await s.waitClose()).code).toBe(1008);
    const s2 = await Sock.open("/v1/ws/presence", ip);
    expect(s2.status).toBe(101);
    s2.close();
    const mbox = newMbox();
    const m = await Sock.open("/v1/ws/mbox", ip, { "NW-Mbox": b64uEncode(mbox) });
    await m.next("challenge");
    m.sendRaw("x".repeat(17 * 1024));
    expect((await m.waitClose()).code).toBe(1008);
    const m2 = await Sock.open("/v1/ws/mbox", ip, { "NW-Mbox": b64uEncode(mbox) });
    expect(m2.status).toBe(101);
    m2.close();
  });

  it("after login a flood still bans the key", async () => {
    const a = await registered();
    const s = await presence(a);
    for (let i = 0; i < 12; i++) s.send({ type: "lobby_clear" });
    expect((await s.waitClose()).code).toBe(1008);
    await expect(presence(a)).rejects.toThrow(/closed 1008/);
  });
});

describe("mailbox: owner budget, per-source caps and the grace period (S3)", () => {
  it("the owner's hello is admitted under a put flood from many sources", async () => {
    const host = await newIdentity();
    const mbox = newMbox();
    expect((await hello(host, mbox)).status).toBe(200);
    let refused = 0;
    for (let i = 0; i < 130; i++) if ((await put(mbox, freshIp(), { to: b64uEncode(randomBytes(16)) })).status === 429) refused++;
    expect(refused).toBeGreaterThan(0); // the hard ceiling (120 a minute) held
    for (let i = 0; i < 3; i++) expect((await hello(host, mbox)).status).toBe(200);
  });

  it("one source gets 20 writes a minute; others still get their share after the total is used", async () => {
    const mbox = newMbox();
    const slot = b64uEncode(randomBytes(16));
    const flood = freshIp();
    let ok = 0;
    for (let i = 0; i < 30; i++) if ((await put(mbox, flood, { slot })).status === 200) ok++;
    expect(ok).toBe(20);
    // Two more sources use up the 60 a minute.
    for (let k = 0; k < 2; k++) {
      const ip = freshIp();
      for (let i = 0; i < 20; i++) expect((await put(mbox, ip, { slot })).status).toBe(200);
    }
    // Past 60: a source with fewer than 4 writes this minute is still admitted; a busy one is not.
    const guest = freshIp();
    for (let i = 0; i < 4; i++) expect((await put(mbox, guest, { slot: b64uEncode(randomBytes(16)) })).status).toBe(200);
    expect((await put(mbox, guest, { slot })).json.error).toBe("mbox_rate");
    // A minute later the source's budget is back.
    await mboxStub(mbox).testHook("clock", MIN + 1000);
    expect((await put(mbox, flood, { slot })).status).toBe(200);
  });

  it("live blobs: 8 per source, 64 in all", async () => {
    const mbox = newMbox();
    const tagPut = (ip) => put(mbox, ip, { to: b64uEncode(randomBytes(16)) });
    const ip = freshIp();
    for (let i = 0; i < 8; i++) expect((await tagPut(ip)).status).toBe(200);
    expect((await tagPut(ip)).json.error).toBe("mbox_full");
    for (let k = 0; k < 7; k++) {
      if (k === 5) await mboxStub(mbox).testHook("clock", MIN + 1000); // a new minute of writes; the blobs live 120 s
      const other = freshIp();
      for (let i = 0; i < 8; i++) expect((await tagPut(other)).status).toBe(200);
    }
    expect((await tagPut(freshIp())).json.error).toBe("mbox_full");
  });

  it("a lapsed slot is kept 10 minutes for its owner; a squatter is refused in that time, also after a restart", async () => {
    const host = await newIdentity();
    const squatter = await newIdentity();
    const mbox = newMbox();
    expect((await hello(host, mbox)).status).toBe(200);
    // The hello lapses (120 s) but the grace period holds the slot for the same key.
    await mboxStub(mbox).testHook("clock", 121_000);
    expect((await mboxStub(mbox).testHook("state")).hello).toBe(false);
    expect((await hello(squatter, mbox)).json.error).toBe("slot_taken");
    // The object restarts (deploy, eviction): the reservation comes back from storage, hashed.
    await evictDurableObject(mboxStub(mbox));
    expect((await hello(squatter, mbox)).json.error).toBe("slot_taken");
    const stored = await mboxStub(mbox).testHook("storage");
    expect(Object.keys(stored)).toEqual(["resv"]);
    expect(Object.keys(stored.resv).sort()).toEqual(["h", "until"]);
    expect(JSON.stringify(stored)).not.toContain(b64uEncode(host.sign.pub));
    expect(JSON.stringify(stored)).not.toContain(b64uEncode(mbox));
    // The owner takes it back at once.
    expect((await hello(host, mbox)).status).toBe(200);
    // Lapsed and past the grace: anyone may take it.
    await mboxStub(mbox).testHook("clock", 121_000 + 15 * MIN);
    expect((await hello(squatter, mbox)).status).toBe(200);
    expect((await hello(host, mbox)).json.error).toBe("slot_taken");
  });

  it("the owner's socket comes back as owner within the grace period", async () => {
    const host = await newIdentity();
    const squatter = await newIdentity();
    const mbox = newMbox();
    await hello(host, mbox);
    await mboxStub(mbox).testHook("clock", 121_000);
    const sq = await mboxSocket(squatter, mbox);
    expect(sq.ready.owner).toBe(false);
    sq.send({ type: "hello", blob: blob() });
    expect((await sq.next("error")).code).toBe("slot_taken");
    const sh = await mboxSocket(host, mbox);
    expect(sh.ready.owner).toBe(true);
    const g = blob(64);
    await put(mbox, freshIp(), { blob: g });
    expect((await sh.next("blob")).blob).toBe(g);
    sq.close();
    sh.close();
  });

  it("sockets: 4 per source; 16 non-owner places, and the owner still gets in", async () => {
    const host = await newIdentity();
    const mbox = newMbox();
    await hello(host, mbox);
    const h = { "NW-Mbox": b64uEncode(mbox) };
    const h2 = { "NW-Mbox": b64uEncode(newMbox()) };
    const ip = freshIp();
    const mine = [];
    for (let i = 0; i < 4; i++) mine.push(await Sock.open("/v1/ws/mbox", ip, h2));
    expect(mine.every((s) => s.status === 101)).toBe(true);
    expect((await Sock.open("/v1/ws/mbox", ip, h2)).status).toBe(429);
    for (const s of mine) s.close();
    const others = [];
    for (let i = 0; i < 16; i++) others.push(await mboxSocket(await newIdentity(), mbox));
    expect(others.every((s) => s.ready)).toBe(true);
    const sh = await mboxSocket(host, mbox);
    expect(sh.ready.owner).toBe(true);
    // a 17th non-owner gets in at the door but is closed once it is known not to be the owner
    const extra = await Sock.open("/v1/ws/mbox", freshIp(), h);
    expect(extra.status).toBe(101);
    const stranger = await newIdentity();
    const ch = await extra.next("challenge");
    const { C, b64uExact } = await import("./helpers.js");
    const sig = await C.sign(stranger.sign.priv, C.wsSigMessage(b64uExact(ch.nonce, 32), stranger.keyId));
    extra.send({ type: "auth", key_id: stranger.key, sig: b64uEncode(sig), sign_pub: b64uEncode(stranger.sign.pub) });
    expect((await extra.waitClose()).code).toBe(4004);
    for (const s of [...others, sh]) s.close();
  });
});

describe("cheap lockouts", () => {
  it("pending requests expire after 30 days", async () => {
    const a = await registered();
    const b = await registered();
    expect((await call(a, "/v1/friends/request", { to: b.key, note: note() })).json.state).toBe("pending");
    try {
      await hub().testHook("clock", 29 * DAY);
      expect((await call(b, "/v1/friends/list", {})).json.incoming.map((r) => r.key_id)).toEqual([a.key]);
      await hub().testHook("clock", 30 * DAY + HOUR);
      expect((await call(b, "/v1/friends/list", {})).json.incoming).toEqual([]);
      expect((await call(a, "/v1/friends/list", {})).json.outgoing).toEqual([]);
      expect(await hub().testHook("sql", `SELECT COUNT(*) AS n FROM reqs WHERE src = '${a.key}'`)).toEqual([{ n: 0 }]);
    } finally {
      await hub().testHook("clock", 0);
    }
  });

  it("identities younger than 7 days hold at most 10 of a target's 50 pending places; 3 a day per /56", async () => {
    const target = await registered();
    for (let i = 0; i < 10; i++) expect((await call(await registered(), "/v1/friends/request", { to: target.key, note: note() })).status).toBe(200);
    const young = await registered();
    expect((await call(young, "/v1/friends/request", { to: target.key, note: note() })).json.error).toBe("target_full");
    const old = await registered();
    await hub().testHook("sql", `UPDATE ids SET day = day - 30 WHERE key_id = '${old.key}'`);
    expect((await call(old, "/v1/friends/request", { to: target.key, note: note() })).json.state).toBe("pending");
    // per source: a fourth request to one target from one /56 in a day is refused
    const at = v6net();
    const t2 = await registered();
    const senders = [];
    for (let i = 0; i < 4; i++) senders.push(await registered(at(9, i)));
    for (let i = 0; i < 3; i++) expect((await call(senders[i], "/v1/friends/request", { to: t2.key, note: note() })).status).toBe(200);
    expect((await call(senders[3], "/v1/friends/request", { to: t2.key, note: note() })).json.error).toBe("request_limit");
  });

  it("a host's asks: 4 an hour per source, so a handful of identities on one address cannot use up its 60", async () => {
    const host = await registered();
    const hs = await presence(host);
    hs.send({ type: "lobby_set", row: await lobbyRow(host) });
    const rowId = (await hs.next("lobby_ok")).row_id;
    const ip = freshIp();
    const ask = async (gs) => {
      const id = b64uEncode(randomBytes(16));
      gs.send({ type: "ask", ask: id, row: rowId, blob: blob(100) });
      return verdict(gs, hs, "ask", id);
    };
    // Five identities on one address, two asks each: every outcome by name (a refusal for another reason, such as a
    // missing row, is not counted as accepted).
    const outcomes = await oneHubLife(async () => {
      const seen = [];
      for (let g = 0; g < 5; g++) {
        const gs = await presence(await registered(ip));
        for (let i = 0; i < 2; i++) seen.push(`g${g}: ${await ask(gs)}`);
        gs.close();
      }
      // a guest from another address still gets through
      const fs = await presence(await registered());
      seen.push(`other address: ${await ask(fs)}`);
      fs.close();
      return seen;
    });
    expect(outcomes).toEqual([
      "g0: passed", "g0: passed", "g1: passed", "g1: passed",
      "g2: ask_limit", "g2: ask_limit", "g3: ask_limit", "g3: ask_limit", "g4: ask_limit", "g4: ask_limit",
      "other address: passed",
    ]);
    hs.close();
  });

  it("gate messages: 4 an hour per source and party, whichever identities send them", async () => {
    const host = await registered();
    const hs = await presence(host);
    hs.send({ type: "lobby_set", row: await lobbyRow(host, { pw: true, salt: b64uEncode(randomBytes(16)) }) });
    const rowId = (await hs.next("lobby_ok")).row_id;
    const ip = freshIp();
    // Three identities on one address, each opening an ask and sending two gate messages; a refused message ends its
    // ask (gate_limit), so the guest stops there. Every outcome by name.
    const outcomes = await oneHubLife(async () => {
      const seen = [];
      for (let g = 0; g < 3; g++) {
        const gs = await presence(await registered(ip));
        const ask = b64uEncode(randomBytes(16));
        gs.send({ type: "ask", ask, row: rowId, blob: blob(100) });
        seen.push(`g${g} ask: ${await verdict(gs, hs, "ask", ask)}`);
        for (let i = 0; i < 2; i++) {
          gs.send({ type: "ask_msg", ask, blob: blob(80) });
          const v = await verdict(gs, hs, "ask_msg", ask);
          seen.push(`g${g} msg: ${v}`);
          if (v !== "passed") break;
        }
        gs.close();
      }
      return seen;
    });
    expect(outcomes).toEqual([
      "g0 ask: passed", "g0 msg: passed", "g0 msg: passed",
      "g1 ask: passed", "g1 msg: passed", "g1 msg: passed",
      "g2 ask: passed", "g2 msg: gate_limit",
    ]);
    hs.close();
  });
});

describe("identity expiry", () => {
  it("an identity unseen for 12 full months is deleted with its edges, requests and blocks", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    const { makeFriends } = await import("./helpers.js");
    await makeFriends(a, b);
    await call(c, "/v1/friends/block", { key_id: a.key });
    await call(a, "/v1/friends/request", { to: c.key, note: note() });
    try {
      // b and c stay active; a does not come back for 13 months.
      for (const m of [6, 12]) {
        await hub().testHook("clock", m * 31 * DAY);
        await call(b, "/v1/friends/list", {});
        await call(c, "/v1/friends/list", {});
      }
      await hub().testHook("clock", 13 * 31 * DAY + DAY);
      await call(b, "/v1/friends/list", {});
      const left = async (t, col) => (await hub().testHook("sql", `SELECT COUNT(*) AS n FROM ${t} WHERE ${col} = '${a.key}'`))[0].n;
      expect(await left("ids", "key_id")).toBe(0);
      expect(await left("edges", "friend")).toBe(0);
      expect(await left("blocks", "blocked")).toBe(0);
      expect(await left("reqs", "src")).toBe(0);
      expect((await hub().testHook("sql", `SELECT COUNT(*) AS n FROM ids WHERE key_id = '${b.key}'`))[0].n).toBe(1);
      expect((await call(b, "/v1/friends/list", {})).json.friends).toEqual([]);
      // a comes back: its launcher registers again (a new, empty identity)
      expect((await call(a, "/v1/friends/list", {})).json.error).toBe("not_registered");
    } finally {
      await hub().testHook("clock", 0);
    }
  });
});

// Second pass P4: nonces only for registered keys, and a hard cap that refuses rather than forgets.
describe("replay memory (review P4)", () => {
  const nonces = async () => (await hub().testHook("state")).nonces;
  const regBody = (id) => ({ dh_pub: b64uEncode(id.dh.pub), dh_sig: b64uEncode(id.dhSig) });
  const signedRoutes = (k) => [
    ["/v1/id/lookup", { code: "NWF-0000-0000-0000-0000" }],
    ["/v1/friends/list", {}],
    ["/v1/friends/request", { to: k, note: note() }],
    ["/v1/friends/accept", { from: k, note: note() }],
    ["/v1/friends/decline", { from: k }],
    ["/v1/friends/remove", { key_id: k }],
    ["/v1/friends/block", { key_id: k }],
    ["/v1/friends/unblock", { key_id: k }],
  ];

  it("a signed flood from unregistered keys records no nonce", async () => {
    const target = await registered();
    const before = await nonces();
    for (let i = 0; i < 12; i++) {
      const stranger = await newIdentity();
      for (const [path, body] of signedRoutes(target.key)) {
        const r = await call(stranger, path, body);
        expect([path, r.status, r.json.error]).toEqual([path, 403, "not_registered"]);
      }
    }
    // a refused registration records nothing either
    await hub().testHook("regCount", 2000);
    try {
      const late = await newIdentity();
      expect((await call(late, "/v1/id/register", regBody(late))).json.error).toBe("register_limit");
    } finally {
      await hub().testHook("regCount", null);
    }
    expect(await nonces()).toBe(before);
  });

  it("registered traffic records its nonces and a replay is refused", async () => {
    const a = await registered();
    const b = await registered();
    const before = await nonces();
    const nonce = b64uEncode(randomBytes(16));
    const ts = Date.now();
    expect((await call(a, "/v1/friends/list", {}, { nonce, ts })).status).toBe(200);
    expect((await call(a, "/v1/id/lookup", { code: b.code })).status).toBe(200);
    expect((await call(a, "/v1/friends/request", { to: b.key, note: note() })).status).toBe(200);
    expect(await nonces()).toBe(before + 3);
    expect((await call(a, "/v1/friends/list", {}, { nonce, ts })).json.error).toBe("replay");
    // registering an existing key again is answered, and its nonce kept
    const rn = b64uEncode(randomBytes(16));
    expect((await call(a, "/v1/id/register", regBody(a), { nonce: rn, ts })).json.existing).toBe(true);
    expect((await call(a, "/v1/id/register", regBody(a), { nonce: rn, ts })).json.error).toBe("replay");
  });

  it("at the cap: new calls get a retryable 429, a replay is still refused, nothing is evicted", async () => {
    const a = await registered();
    const fresh = await newIdentity();
    const nonce = b64uEncode(randomBytes(16));
    const ts = Date.now();
    expect((await call(a, "/v1/friends/list", {}, { nonce, ts })).status).toBe(200);
    const full = await nonces();
    await hub().testHook("nonceCap", full);
    try {
      const r = await call(a, "/v1/friends/list", {});
      expect([r.status, r.json.error]).toEqual([429, "rate_limited"]);
      expect((await call(a, "/v1/friends/list", {}, { nonce, ts })).json.error).toBe("replay");
      expect((await call(fresh, "/v1/id/register", regBody(fresh))).json.error).toBe("rate_limited");
      expect((await call(await newIdentity(), "/v1/friends/list", {})).json.error).toBe("not_registered");
      expect(await nonces()).toBe(full);
      // the expiry sweep frees the memory: calls go through again
      await hub().testHook("clock", 241_000);
      expect((await call(a, "/v1/friends/list", {})).status).toBe(200);
      expect(await nonces()).toBeLessThan(full); // earlier tests ran the clock ahead: a few stay live
    } finally {
      await hub().testHook("clock", 0);
      await hub().testHook("nonceCap", null);
    }
  });
});

// Second pass P3: a socket that closes while its signature is checked leaves nothing behind. The `hold` test hook
// makes the object wait after the check, so the close event runs in that gap.
describe("a socket closed during a signature check (review P3)", () => {
  const pause = (ms) => new Promise((r) => setTimeout(r, ms));
  // Sends `frame` with the object holding after its check, closes the socket during the hold, waits it out.
  async function closeDuring(stub, s, frame) {
    await stub.testHook("hold", 300);
    try {
      s.send(frame);
      await pause(60);
      s.close();
      await s.waitClose(500);
      await pause(400);
    } finally {
      await stub.testHook("hold", 0);
    }
  }

  it("presence auth: the key is not left online, so its friends still get offline", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    const sb = await presence(b);
    const keys = (await hub().testHook("state")).keys;
    const s1 = await Sock.open("/v1/ws/presence", a.ip);
    const ch = await s1.next("challenge");
    const sig = await C.sign(a.sign.priv, C.wsSigMessage(b64uExact(ch.nonce, 32), a.keyId));
    await closeDuring(hub(), s1, { type: "auth", key_id: a.key, sig: b64uEncode(sig) });
    expect((await hub().testHook("state")).keys).toBe(keys);
    const s2 = await presence(a);
    s2.send(statusFrame([b]));
    expect((await sb.next("status")).from).toBe(a.key);
    s2.close();
    expect((await sb.next("offline")).from).toBe(a.key);
    sb.close();
  });

  it("lobby_set: no row is listed for the closed socket", async () => {
    const h = await registered();
    const s = await presence(h);
    const rows = (await hub().testHook("state")).rows;
    const row = await lobbyRow(h);
    await closeDuring(hub(), s, { type: "lobby_set", row });
    expect((await hub().testHook("state")).rows).toBe(rows);
    expect((await hub().lobbyList()).rows.find((r) => r.row_id === row.row_id)).toBeUndefined();
  });

  it("mailbox socket hello: no hello is posted for an owner that is gone", async () => {
    const host = await registered();
    const mbox = randomBytes(16);
    const s = await mboxSocket(host, mbox);
    await closeDuring(mboxStub(mbox), s, { type: "hello", blob: blob() });
    expect((await mboxStub(mbox).testHook("state")).hello).toBe(false);
  });
});

// Mailbox replay memory: the same rule as the Hub's (P4), per mailbox.
describe("mailbox replay memory", () => {
  const nonces = async (mbox) => (await mboxStub(mbox).testHook("state")).nonces;
  const hello = (who, mbox, opts) => ownerBody(who, mbox, { blob: blob() }, opts).then((b) => post("/v1/mbox/hello", b));
  const take = (who, mbox, opts) => ownerBody(who, mbox, {}, opts).then((b) => post("/v1/mbox/take", b));

  it("a flood from keys that do not own the slot records no nonce", async () => {
    const host = await registered();
    const mbox = randomBytes(16);
    // nobody owns the slot yet: a take records nothing
    expect((await take(await newIdentity(), mbox)).json.error).toBe("not_owner");
    expect(await nonces(mbox)).toBe(0);
    expect((await hello(host, mbox)).status).toBe(200);
    expect(await nonces(mbox)).toBe(1);
    for (let i = 0; i < 15; i++) {
      const stranger = await newIdentity();
      expect((await hello(stranger, mbox)).json.error).toBe("slot_taken");
      expect((await take(stranger, mbox)).json.error).toBe("not_owner");
    }
    expect(await nonces(mbox)).toBe(1);
  });

  it("the owner's calls record their nonces and a replay is refused", async () => {
    const host = await registered();
    const mbox = randomBytes(16);
    const nonce = randomBytes(16);
    const ts = Date.now();
    expect((await hello(host, mbox, { nonce, ts })).status).toBe(200);
    expect((await hello(host, mbox, { nonce, ts })).json.error).toBe("replay");
    const tn = randomBytes(16);
    expect((await take(host, mbox, { nonce: tn, ts })).status).toBe(200);
    expect((await take(host, mbox, { nonce: tn, ts })).json.error).toBe("replay");
    expect(await nonces(mbox)).toBe(2);
  });

  it("at the cap: a retryable 429, replays still refused, nothing evicted", async () => {
    const host = await registered();
    const mbox = randomBytes(16);
    const nonce = randomBytes(16);
    const ts = Date.now();
    expect((await hello(host, mbox, { nonce, ts })).status).toBe(200);
    expect((await take(host, mbox)).status).toBe(200);
    await mboxStub(mbox).testHook("nonceCap", 2);
    try {
      for (const r of [await hello(host, mbox), await take(host, mbox)]) expect([r.status, r.json.error]).toEqual([429, "rate_limited"]);
      expect((await hello(host, mbox, { nonce, ts })).json.error).toBe("replay");
      expect((await hello(await newIdentity(), mbox)).json.error).toBe("slot_taken");
      expect((await take(await newIdentity(), mbox)).json.error).toBe("not_owner");
      expect(await nonces(mbox)).toBe(2);
      // the expiry sweep frees the memory; the slot is still reserved for the host
      await mboxStub(mbox).testHook("clock", 241_000);
      expect((await hello(host, mbox)).status).toBe(200);
      expect(await nonces(mbox)).toBe(1);
    } finally {
      await mboxStub(mbox).testHook("clock", 0);
      await mboxStub(mbox).testHook("nonceCap", null);
    }
  });
});
