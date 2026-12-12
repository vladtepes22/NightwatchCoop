import { describe, it, expect } from "vitest";
import { evictDurableObject } from "cloudflare:test";
import {
  registered, presence, Sock, makeFriends, statusFrame, hub, freshIp, newIdentity, b64uEncode, b64uExact, randomBytes, C, call, blob,
} from "./helpers.js";

describe("socket authentication (PROTOCOL 1.11)", () => {
  it("challenge, auth, ready", async () => {
    const a = await registered();
    const s = await presence(a);
    expect(s.ready.sockets).toBe(1);
    s.close();
  });

  it("closes a socket that does not answer the challenge in 10 s", async () => {
    const s = await Sock.open("/v1/ws/presence");
    await s.next("challenge");
    try {
      await hub().testHook("clock", 11_000);
      await hub().testHook("sweep");
    } finally {
      await hub().testHook("clock", 0);
    }
    expect((await s.waitClose()).code).toBe(4002);
  });

  it("closes on a wrong answer, on any other first frame, and for an unregistered key", async () => {
    const a = await registered();
    const s = await Sock.open("/v1/ws/presence");
    await s.next("challenge");
    s.send({ type: "auth", key_id: a.key, sig: b64uEncode(randomBytes(64)) });
    expect((await s.waitClose()).code).toBe(4001);

    const s2 = await Sock.open("/v1/ws/presence");
    await s2.next("challenge");
    s2.send({ type: "status", hidden: true });
    expect((await s2.waitClose()).code).toBe(4001);

    const ghost = await newIdentity();
    const s3 = await Sock.open("/v1/ws/presence");
    const ch = await s3.next("challenge");
    const sig = await C.sign(ghost.sign.priv, C.wsSigMessage(b64uExact(ch.nonce, 32), ghost.keyId));
    s3.send({ type: "auth", key_id: ghost.key, sig: b64uEncode(sig) });
    expect((await s3.waitClose()).code).toBe(4003);
  });

  it("a signature over another challenge does not verify", async () => {
    const a = await registered();
    const s = await Sock.open("/v1/ws/presence");
    await s.next("challenge");
    const sig = await C.sign(a.sign.priv, C.wsSigMessage(randomBytes(32), a.keyId));
    s.send({ type: "auth", key_id: a.key, sig: b64uEncode(sig) });
    expect((await s.waitClose()).code).toBe(4001);
  });
});

describe("socket limits", () => {
  it("closes on a 17 KiB frame with 1008 and bans the key for 10 minutes", async () => {
    const a = await registered();
    const s = await presence(a);
    s.sendRaw(JSON.stringify({ type: "status", body: "x".repeat(17 * 1024) }));
    expect((await s.waitClose()).code).toBe(1008);
    const s2 = await Sock.open("/v1/ws/presence", a.ip);
    const ch = await s2.next("challenge");
    const sig = await C.sign(a.sign.priv, C.wsSigMessage(b64uExact(ch.nonce, 32), a.keyId));
    s2.send({ type: "auth", key_id: a.key, sig: b64uEncode(sig) });
    const c = await s2.waitClose();
    expect(c.code).toBe(1008);
    expect(c.reason).toBe("banned");
  });

  it("closes on the 11th frame within 10 s", async () => {
    const a = await registered();
    const s = await presence(a);
    for (let i = 0; i < 9; i++) s.send({ type: "lobby_clear" }); // auth used one token
    for (let i = 0; i < 9; i++) await s.next("lobby_ok");
    s.send({ type: "lobby_clear" });
    expect((await s.waitClose()).code).toBe(1008);
  });

  it("a 4th socket of one identity closes the oldest", async () => {
    const a = await registered();
    const s1 = await presence(a);
    const s2 = await presence(a);
    const s3 = await presence(a);
    expect(s3.ready.sockets).toBe(3);
    const s4 = await presence(a);
    expect(s4.ready.sockets).toBe(3);
    expect((await s1.waitClose()).code).toBe(4000);
    expect(s2.closed).toBe(null);
    for (const s of [s2, s3, s4]) s.close();
  });

  it("accepts 8 live sockets per IP and refuses the 9th", async () => {
    const ip = freshIp();
    const socks = [];
    for (let i = 0; i < 8; i++) {
      const s = await Sock.open("/v1/ws/presence", ip);
      expect(s.status).toBe(101);
      socks.push(s);
    }
    const ninth = await Sock.open("/v1/ws/presence", ip);
    expect(ninth.status).toBe(429);
    socks[0].close();
    await socks[0].waitClose(500);
    for (const s of socks) s.close();
  });

  it("silent unauthenticated sockets lose their place to a new socket after 10 s", async () => {
    const ip = freshIp();
    const socks = [];
    for (let i = 0; i < 8; i++) socks.push(await Sock.open("/v1/ws/presence", ip));
    expect((await Sock.open("/v1/ws/presence", ip)).status).toBe(429);
    try {
      await hub().testHook("clock", 11_000);
      const next = await Sock.open("/v1/ws/presence", ip); // the open itself sweeps
      expect(next.status).toBe(101);
      expect((await socks[0].waitClose()).code).toBe(4002);
      next.close();
    } finally {
      await hub().testHook("clock", 0);
    }
  });

  it("answers the keep-alive ping without the object's code", async () => {
    const a = await registered();
    const s = await presence(a);
    const before = (await hub().devCounters()).ws_in;
    s.sendRaw('{"type":"ping"}');
    await s.next("pong");
    expect((await hub().devCounters()).ws_in).toBe(before);
    s.close();
  });
});

describe("status and invites", () => {
  it("fans a status out to online friends, each with its own wrap; strangers get nothing", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    const stranger = await registered();
    await makeFriends(a, b);
    await makeFriends(a, c);
    const [sa, sb, sc, sx] = await Promise.all([presence(a), presence(b), presence(c), presence(stranger)]);
    const frame = statusFrame([b, c, stranger]);
    sa.send(frame);
    const gb = await sb.next("status");
    const gc = await sc.next("status");
    expect(gb.from).toBe(a.key);
    expect(gb.body).toBe(frame.body);
    const wraps = b64uExact(frame.wraps, 76 * 3);
    expect(gb.wrap).toBe(b64uEncode(wraps.slice(16, 76)));
    expect(gc.wrap).toBe(b64uEncode(wraps.slice(76 + 16, 152)));
    expect(await sx.none("status")).toBe(true);
    for (const s of [sa, sb, sc, sx]) s.close();
  });

  it("a friend coming online gets the cached status; going offline is announced", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    const sa = await presence(a);
    sa.send(statusFrame([b]));
    await new Promise((r) => setTimeout(r, 50));
    const sb = await presence(b);
    expect((await sb.next("status")).from).toBe(a.key);
    sa.close();
    expect((await sb.next("offline")).from).toBe(a.key);
    sb.close();
  });

  it("appear offline: a hidden status is not forwarded and reads as offline", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    const sa = await presence(a);
    const sb = await presence(b);
    sa.send(statusFrame([b]));
    await sb.next("status");
    sa.send({ type: "status", hidden: true });
    expect((await sb.next("offline")).from).toBe(a.key);
    const sb2 = await presence(b);
    expect(await sb2.none("status")).toBe(true);
    // invites to a hidden identity are dropped
    sb.send({ type: "invite", to: a.key, blob: blob() });
    expect(await sb.next("invite_ack")).toEqual({ type: "invite_ack", delivered: false });
    expect(await sa.none("invite")).toBe(true);
    for (const s of [sa, sb, sb2]) s.close();
  });

  it("status_more adds wraps for more friends", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    await makeFriends(a, b);
    await makeFriends(a, c);
    const [sa, sb, sc] = await Promise.all([presence(a), presence(b), presence(c)]);
    const first = statusFrame([b]);
    sa.send(first);
    await sb.next("status");
    const more = statusFrame([c]);
    sa.send({ type: "status_more", wraps: more.wraps });
    const gc = await sc.next("status");
    expect(gc.body).toBe(first.body);
    for (const s of [sa, sb, sc]) s.close();
  });

  it("invites pass only between mutual friends and stop after a block", async () => {
    const a = await registered();
    const b = await registered();
    const x = await registered();
    await makeFriends(a, b);
    const [sa, sb, sx] = await Promise.all([presence(a), presence(b), presence(x)]);
    sb.send(statusFrame([a]));
    sx.send(statusFrame([]));
    const inv = blob(100);
    sa.send({ type: "invite", to: b.key, blob: inv });
    const got = await sb.next("invite");
    expect(got).toEqual({ type: "invite", from: a.key, blob: inv });
    expect(await sa.next("invite_ack")).toEqual({ type: "invite_ack", delivered: true });
    sa.send({ type: "invite", to: x.key, blob: blob() });
    expect(await sa.next("invite_ack")).toEqual({ type: "invite_ack", delivered: false });
    expect(await sx.none("invite")).toBe(true);
    await call(b, "/v1/friends/block", { key_id: a.key });
    expect((await sa.next("offline")).from).toBe(b.key);
    sa.send({ type: "invite", to: b.key, blob: blob() });
    expect(await sa.next("invite_ack")).toEqual({ type: "invite_ack", delivered: false });
    expect(await sb.none("invite")).toBe(true);
    for (const s of [sa, sb, sx]) s.close();
  });

  it("friend events reach online sockets", async () => {
    const a = await registered();
    const b = await registered();
    const sb = await presence(b);
    await call(a, "/v1/friends/request", { to: b.key, note: blob(40) });
    await sb.next("friends_changed");
    sb.close();
  });

  it("refuses unknown frame types and bad fields with an error frame", async () => {
    const a = await registered();
    const s = await presence(a);
    s.send({ type: "teleport" });
    expect((await s.next("error")).code).toBe("unknown_type");
    s.send({ type: "invite", to: "short", blob: blob() });
    expect(await s.next("error")).toEqual({ type: "error", code: "bad_field", field: "to", ref: "invite" });
    s.send({ type: "status", body: blob(), wraps: b64uEncode(randomBytes(75)) });
    expect((await s.next("error")).field).toBe("wraps");
    s.close();
  });
});

describe("state loss", () => {
  it("after the object restarts, open sockets get a resync and statuses come back", async () => {
    const a = await registered();
    const b = await registered();
    await makeFriends(a, b);
    const sa = await presence(a);
    const sb = await presence(b);
    sa.send(statusFrame([b]));
    await sb.next("status");
    await evictDurableObject(hub()); // sockets hibernate, memory is gone
    sb.send(statusFrame([a])); // any event wakes it
    await sa.next("resync");
    await sb.next("resync");
    // a launcher answers resync by sending its status again
    const again = statusFrame([b]);
    sa.send(again);
    expect((await sb.next("status")).body).toBe(again.body);
    sa.close();
    sb.close();
  });
});

describe("online frame (PROTOCOL 3.2)", () => {
  const keys = async () => (await hub().testHook("state")).keys;
  const quiet = async (...socks) => {
    for (const x of socks) expect(await x.none("online")).toBe(true);
  };

  it("is sent after ready, follows the count at most once a minute and never repeats a number", async () => {
    const a = await registered();
    const b = await registered();
    const c = await registered();
    const sa = await presence(a);
    const first = (await sa.next("online")).n;
    expect(first).toBeGreaterThanOrEqual(1);
    // a second socket of the same identity is not counted twice
    const sa2 = await presence(a);
    expect((await sa2.next("online")).n).toBe(first);
    expect(await keys()).toBeGreaterThanOrEqual(1);
    const hide = (s) => s.send({ type: "status", hidden: true });
    let clock = 0;
    const tick = async (ms) => {
      clock += ms;
      await hub().testHook("clock", clock);
    };
    try {
      // bring the shown number up to the live one, so the rest is exact
      // (a second identity first, so the shown number is 2 or 1 whatever earlier tests left, then back to 1:
      // that opens a fresh minute window)
      await tick(61_000);
      const sz = await presence(await registered());
      await sz.next("online");
      sz.close();
      for (let i = 0; i < 50 && (await keys()) > 1; i++) await new Promise((r) => setTimeout(r, 20));
      await tick(61_000);
      hide(sa);
      let shown = -1;
      const live0 = await keys();
      for (let i = 0; i < 3 && shown !== live0; i++) shown = (await sa.next("online")).n; // skips the 2 sz caused
      expect(shown).toBe(live0);
      for (let i = 0, v = -1; i < 3 && v !== live0; i++) v = (await sa2.next("online")).n;
      // a second identity within the minute changes nothing
      const sb = await presence(b);
      expect((await sb.next("online")).n).toBe(shown);
      hide(sb);
      await quiet(sa, sb);
      // after the minute: one frame to every socket
      await tick(61_000);
      hide(sb);
      for (const x of [sa, sa2, sb]) expect((await x.next("online")).n).toBe(shown + 1);
      // unchanged: nothing is sent, however many events
      await tick(1_000);
      hide(sa);
      hide(sb);
      await quiet(sa, sb);
      // a close is reported after the minute, not before
      sb.close();
      for (let i = 0; i < 50 && (await keys()) > shown; i++) await new Promise((r) => setTimeout(r, 20));
      hide(sa);
      await quiet(sa);
      await tick(61_000);
      hide(sa);
      expect((await sa.next("online")).n).toBe(shown);
      // a new socket gets the number the others hold
      const sc = await presence(c);
      expect((await sc.next("online")).n).toBe(shown);
      sc.close();
    } finally {
      await hub().testHook("clock", 0);
    }
    sa.close();
    sa2.close();
  });

  it("a socket that joins within the minute after the last one left is never told 0", async () => {
    for (let i = 0; i < 100 && (await keys()) > 0; i++) await new Promise((r) => setTimeout(r, 20));
    expect(await keys()).toBe(0);
    const a = await registered();
    let clock = 5_000_000;
    await hub().testHook("clock", clock);
    try {
      const sa = await presence(a);
      expect((await sa.next("online")).n).toBe(1);
      sa.close();
      for (let i = 0; i < 100 && (await keys()) > 0; i++) await new Promise((r) => setTimeout(r, 20));
      await hub().testHook("clock", (clock += 20_000));
      const sa2 = await presence(a);
      expect((await sa2.next("online")).n).toBe(1);
      sa2.close();
    } finally {
      await hub().testHook("clock", 0);
    }
  });
});
