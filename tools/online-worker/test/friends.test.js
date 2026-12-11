import { describe, it, expect } from "vitest";
import { registered, call, note, makeFriends, hub, freshIp, newIdentity, register } from "./helpers.js";

const list = async (a) => (await call(a, "/v1/friends/list", {})).json;

describe("friend notes after a rename", () => {
  it("a new note replaces the one the friend's list returns; the other side's stays", async () => {
    const a = await registered();
    const b = await registered();
    const first = note();
    const bs = note();
    await call(a, "/v1/friends/request", { to: b.key, note: first });
    await call(b, "/v1/friends/accept", { from: a.key, note: bs });
    const renamed = note();
    const r = await call(a, "/v1/friends/notes", { notes: [{ to: b.key, note: renamed }] });
    expect(r.status).toBe(200);
    expect(r.json).toEqual({ updated: 1 });
    expect((await list(b)).friends.map((f) => [f.key_id, f.note])).toEqual([[a.key, renamed]]);
    expect((await list(a)).friends.map((f) => [f.key_id, f.note])).toEqual([[b.key, bs]]);
  });

  it("skips entries that name no friend and never makes an edge", async () => {
    const a = await registered();
    const b = await registered();
    const stranger = await registered();
    const pending = await registered();
    await makeFriends(a, b);
    await call(a, "/v1/friends/request", { to: pending.key, note: note() });
    const renamed = note();
    const r = await call(a, "/v1/friends/notes", {
      notes: [{ to: stranger.key, note: note() }, { to: b.key, note: renamed }, { to: pending.key, note: note() }, { to: a.key, note: note() }],
    });
    expect(r.json).toEqual({ updated: 1 });
    expect((await list(stranger)).friends).toEqual([]);
    expect((await list(pending)).friends).toEqual([]);
    expect((await list(a)).friends.map((f) => f.key_id)).toEqual([b.key]);
    expect((await list(b)).friends[0].note).toBe(renamed);
  });

  it("refuses more than 32 notes, a short note, unknown keys and an unregistered caller", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    const many = [];
    for (let i = 0; i < 33; i++) many.push({ to: b.key, note: note() });
    expect((await call(a, "/v1/friends/notes", { notes: many })).status).toBe(400);
    expect((await call(a, "/v1/friends/notes", { notes: many.slice(0, 32) })).json).toEqual({ updated: 32 });
    expect((await call(a, "/v1/friends/notes", { notes: [{ to: b.key, note: "AAAA" }] })).status).toBe(400);
    expect((await call(a, "/v1/friends/notes", { notes: [{ to: b.key, note: note(), more: 1 }] })).status).toBe(400);
    expect((await call(a, "/v1/friends/notes", {})).status).toBe(400);
    const ghost = await newIdentity();
    expect((await call(ghost, "/v1/friends/notes", { notes: [] })).json.error).toBe("not_registered");
  });

  it("the 31st call in an hour is refused", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    for (let i = 0; i < 30; i++) expect((await call(a, "/v1/friends/notes", { notes: [{ to: b.key, note: note() }] })).status).toBe(200);
    const r = await call(a, "/v1/friends/notes", { notes: [{ to: b.key, note: note() }] });
    expect(r.status).toBe(429);
    expect(r.json.error).toBe("note_limit");
  });
});

describe("friend requests", () => {
  it("request, accept, list with keys and notes both ways", async () => {
    const a = await registered();
    const b = await registered();
    const n1 = note();
    const n2 = note();
    expect((await call(a, "/v1/friends/request", { to: b.key, note: n1 })).json).toEqual({ state: "pending" });
    const lb = await list(b);
    expect(lb.incoming.map((r) => [r.key_id, r.note, r.sign_pub])).toEqual([[a.key, n1, (await import("./helpers.js")).b64uEncode(a.sign.pub)]]);
    expect((await list(a)).outgoing.map((r) => r.key_id)).toEqual([b.key]);
    expect((await call(b, "/v1/friends/accept", { from: a.key, note: n2 })).json).toEqual({ state: "friends" });
    const la = await list(a);
    const lb2 = await list(b);
    expect(la.friends.map((f) => [f.key_id, f.note])).toEqual([[b.key, n2]]);
    expect(lb2.friends.map((f) => [f.key_id, f.note])).toEqual([[a.key, n1]]);
    expect(la.friends[0].dh_pub).toBeTruthy();
    expect(la.incoming).toEqual([]);
    expect(lb2.incoming).toEqual([]);
  });

  it("two crossing requests make a friendship", async () => {
    const a = await registered();
    const b = await registered();
    await call(a, "/v1/friends/request", { to: b.key, note: note() });
    expect((await call(b, "/v1/friends/request", { to: a.key, note: note() })).json.state).toBe("friends");
    expect((await list(a)).friends.length).toBe(1);
  });

  it("decline removes the request; accept without a request fails", async () => {
    const a = await registered();
    const b = await registered();
    await call(a, "/v1/friends/request", { to: b.key, note: note() });
    expect((await call(b, "/v1/friends/decline", { from: a.key })).status).toBe(200);
    expect((await list(b)).incoming).toEqual([]);
    expect((await call(b, "/v1/friends/accept", { from: a.key, note: note() })).json.error).toBe("no_request");
  });

  it("refuses a request to oneself and to an unknown key", async () => {
    const a = await registered();
    const ghost = await newIdentity();
    expect((await call(a, "/v1/friends/request", { to: a.key, note: note() })).json.error).toBe("self");
    expect((await call(a, "/v1/friends/request", { to: ghost.key, note: note() })).json.error).toBe("unknown_identity");
  });

  it("the 11th request in an hour is refused; 50 a day", async () => {
    const a = await registered();
    const targets = [];
    for (let i = 0; i < 51; i++) targets.push(await registered());
    for (let i = 0; i < 10; i++) expect((await call(a, "/v1/friends/request", { to: targets[i].key, note: note() })).status).toBe(200);
    const r = await call(a, "/v1/friends/request", { to: targets[10].key, note: note() });
    expect(r.status).toBe(429);
    expect(r.json.error).toBe("request_limit");
    // Advance past the hour four times: 10 more each, then the day cap of 50 holds.
    let sent = 10;
    try {
      for (let h = 1; h <= 4; h++) {
        await hub().testHook("clock", h * 3_600_000 + 1000);
        for (let i = 0; i < 10; i++) {
          const res = await call(a, "/v1/friends/request", { to: targets[sent].key, note: note() }, { ts: Date.now() + 0 });
          if (res.status !== 200) throw new Error(`${sent} ${res.status} ${res.text}`);
          sent++;
        }
      }
      expect(sent).toBe(50);
      await hub().testHook("clock", 5 * 3_600_000 + 2000);
      const r2 = await call(a, "/v1/friends/request", { to: targets[50].key, note: note() });
      expect(r2.json.error).toBe("request_limit");
    } finally {
      await hub().testHook("clock", 0);
    }
  });

  it("the 51st pending request to one target is refused", async () => {
    const target = await registered();
    for (let i = 0; i < 50; i++) {
      const s = await registered();
      // older than 7 days (young identities hold at most 10 of the 50 places: test/abuse.test.js)
      await hub().testHook("sql", `UPDATE ids SET day = day - 30 WHERE key_id = '${s.key}'`);
      expect((await call(s, "/v1/friends/request", { to: target.key, note: note() })).status).toBe(200);
    }
    const last = await registered();
    await hub().testHook("sql", `UPDATE ids SET day = day - 30 WHERE key_id = '${last.key}'`);
    const r = await call(last, "/v1/friends/request", { to: target.key, note: note() });
    expect(r.status).toBe(429);
    expect(r.json.error).toBe("target_full");
  });

  it("a request to a blocker is dropped silently", async () => {
    const a = await registered();
    const b = await registered();
    expect((await call(b, "/v1/friends/block", { key_id: a.key })).status).toBe(200);
    const r = await call(a, "/v1/friends/request", { to: b.key, note: note() });
    expect(r.status).toBe(200);
    expect(r.json).toEqual({ state: "pending" });
    expect((await list(b)).incoming).toEqual([]);
    expect((await list(b)).blocked).toEqual([a.key]);
    // The blocker cannot request either until unblocking.
    expect((await call(b, "/v1/friends/request", { to: a.key, note: note() })).json.error).toBe("you_blocked");
    await call(b, "/v1/friends/unblock", { key_id: a.key });
    expect((await list(b)).blocked).toEqual([]);
  });

  it("block and remove end a friendship", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    await makeFriends(a, b);
    await makeFriends(a, c);
    await call(a, "/v1/friends/remove", { key_id: b.key });
    expect((await list(b)).friends).toEqual([]);
    await call(c, "/v1/friends/block", { key_id: a.key });
    expect((await list(a)).friends).toEqual([]);
  });

  it("the friend cap is 200", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    // Seed 200 edges directly (identities are not needed for the count).
    const rows = [];
    for (let i = 0; i < 200; i++) rows.push(`('${a.key}', 'seed-${i}', 1, NULL)`);
    await hub().testHook("sql", `INSERT INTO edges (owner, friend, since, note) VALUES ${rows.join(",")}`);
    expect((await call(a, "/v1/friends/request", { to: b.key, note: note() })).json.error).toBe("friend_cap");
    await call(c, "/v1/friends/request", { to: a.key, note: note() });
    expect((await call(a, "/v1/friends/accept", { from: c.key, note: note() })).json.error).toBe("friend_cap");
  });
});

describe("join statistics", () => {
  it("counts outcomes per day and lists them", async () => {
    const ip = freshIp();
    for (const o of ["direct", "direct", "vpn", "failed"]) {
      const r = await (await import("./helpers.js")).post("/v1/stats/join", { outcome: o }, ip);
      expect(r.status).toBe(200);
    }
    expect((await (await import("./helpers.js")).post("/v1/stats/join", { outcome: "teleport" }, ip)).status).toBe(400);
    const today = (await hub().stats()).days.at(-1).joins;
    expect(today.direct).toBeGreaterThanOrEqual(2);
    expect(today.vpn).toBeGreaterThanOrEqual(1);
    expect(Object.keys(today).sort()).toEqual(["direct", "failed", "ipv6", "member_relay", "refused", "relay", "vpn"]);
  });

  it("caps one IP at 30 a day", async () => {
    const { post } = await import("./helpers.js");
    const ip = freshIp();
    let refused = 0;
    for (let i = 0; i < 32; i++) if ((await post("/v1/stats/join", { outcome: "ipv6" }, ip)).status === 429) refused++;
    expect(refused).toBe(2);
  });
});

export { register };
