import { describe, it, expect } from "vitest";
import { exports } from "cloudflare:workers";
import { evictDurableObject } from "cloudflare:test";
import { registered, presence, lobbyRow, raw, hub, freshIp, blob, b64uEncode, b64uExact, randomBytes, utf8, C, Sock } from "./helpers.js";
import { LOBBY_CACHE_KEY, SOCKETS_PER_IP } from "../src/limits.js";

// The Hub's test clock only moves forward in this file (token buckets refill with it).
let clock = 0;
async function tick(ms) {
  clock += ms;
  await hub().testHook("clock", clock);
}

async function lobby() {
  await caches.default.delete(LOBBY_CACHE_KEY);
  return (await raw("/v1/lobby", { headers: { "NW-Dev-IP": freshIp() } })).json.rows;
}

async function host(extra = {}, ip) {
  const h = await registered(ip);
  const s = await presence(h);
  const row = await lobbyRow(h, extra);
  s.send({ type: "lobby_set", row });
  await s.next("lobby_ok");
  return { h, s, row };
}

describe("lobby rows", () => {
  it("a row lives with the host's socket; the Worker adds the key, tail and time", async () => {
    const { h, s, row } = await host({ route: "vpn", name: "Party_1", mods: "  Cinder​  Swarm‮ " });
    const rows = await lobby();
    const mine = rows.find((r) => r.row_id === row.row_id);
    expect(mine.host).toBe(h.key);
    expect(mine.sign_pub).toBe(b64uEncode(h.sign.pub));
    expect(mine.tail).toBe(h.code.slice(-4));
    expect(mine.route).toBe("vpn");
    expect(mine.mods).toBe("Cinder Swarm");
    expect(mine.name).toBe("Party_1");
    s.close();
    await s.waitClose(500);
    await new Promise((r) => setTimeout(r, 50));
    expect((await lobby()).find((r) => r.row_id === row.row_id)).toBeUndefined();
  });

  it("a row survives the Hub losing its memory (idle shutdown): the waking list request has it", async () => {
    const { s, row } = await host();
    await evictDurableObject(hub());
    expect((await lobby()).find((r) => r.row_id === row.row_id)).toBeDefined();
    s.send({ type: "lobby_clear" });
    await s.next("lobby_ok");
    await evictDurableObject(hub());
    expect((await lobby()).find((r) => r.row_id === row.row_id)).toBeUndefined();
    s.close();
  });

  it("one row per identity: a second row replaces the first", async () => {
    const { h, s, row } = await host();
    const row2 = await lobbyRow(h);
    s.send({ type: "lobby_set", row: row2 });
    await s.next("lobby_ok");
    const ids = (await lobby()).filter((r) => r.host === h.key).map((r) => r.row_id);
    expect(ids).toEqual([row2.row_id]);
    expect(ids).not.toContain(row.row_id);
    s.close();
  });

  it("two rows per IP", async () => {
    const ip = freshIp();
    const a = await host({}, ip);
    const b = await host({}, ip);
    const c = await registered(ip);
    const sc = await presence(c);
    sc.send({ type: "lobby_set", row: await lobbyRow(c) });
    expect((await sc.next("error")).code).toBe("lobby_ip_limit");
    for (const x of [a.s, b.s, sc]) x.close();
  });

  it("per-address caps hold after the Hub loses its memory: sockets and rows opened before still count", async () => {
    const ip = freshIp();
    const a = await host({}, ip);
    const b = await host({}, ip);
    const extra = [];
    for (let i = 0; i < SOCKETS_PER_IP - 3; i++) extra.push(await Sock.open("/v1/ws/presence", ip));
    await evictDurableObject(hub());
    const c = await registered(ip);
    const sc = await presence(c); // the 8th socket of this address
    sc.send({ type: "lobby_set", row: await lobbyRow(c) });
    expect((await sc.next("error")).code).toBe("lobby_ip_limit");
    expect((await Sock.open("/v1/ws/presence", ip)).status).toBe(429);
    for (const x of [a.s, b.s, sc, ...extra]) x.close();
  });

  it("strict row schema", async () => {
    const h = await registered();
    const s = await presence(h);
    const cases = [
      [{ route: "lan" }, "route"],
      [{ players: 5, max: 4 }, "players"],
      [{ max: 9 }, "max"],
      [{ pw: true }, "salt"],
      [{ name: "bad name!" }, "name"],
      [{ build: "has space" }, "build"],
      [{ rules: [1, 256] }, "rules"],
      [{ ng: -1 }, "ng"],
      [{ sess_sig: b64uEncode(randomBytes(64)) }, "sess_sig"],
    ];
    for (const [extra, field] of cases) {
      s.send({ type: "lobby_set", row: await lobbyRow(h, extra) });
      const e = await s.next("error");
      expect([e.code, e.field]).toEqual(["bad_field", field]);
      await tick(1000); // stay under 10 frames / 10 s
    }
    const extraKey = await lobbyRow(h);
    extraKey.ip = "x";
    s.send({ type: "lobby_set", row: extraKey });
    expect((await s.next("error")).code).toBe("unknown_key");
    s.close();
  });

  it("the list is served from the cache for 10 s", async () => {
    await caches.default.delete(LOBBY_CACHE_KEY);
    const ip = freshIp();
    await raw("/v1/lobby", { headers: { "NW-Dev-IP": ip } });
    const before = (await hub().devCounters()).rpc;
    for (let i = 0; i < 5; i++) expect((await raw("/v1/lobby", { headers: { "NW-Dev-IP": ip } })).status).toBe(200);
    expect((await hub().devCounters()).rpc).toBe(before);
  });
});

describe("code release and password gate", () => {
  it("forwards a sealed ask and its reply between guest and host", async () => {
    const { h, s: hs, row } = await host();
    const g = await registered();
    const gs = await presence(g);
    const ask = b64uEncode(randomBytes(16));
    const q = blob(150);
    gs.send({ type: "ask", ask, row: row.row_id, blob: q });
    const got = await hs.next("ask");
    expect(got).toEqual({ type: "ask", ask, row: row.row_id, from: g.key, sign_pub: b64uEncode(g.sign.pub), blob: q });
    const a = blob(300);
    hs.send({ type: "ask_reply", ask, blob: a, end: true });
    expect(await gs.next("ask_reply")).toEqual({ type: "ask_reply", ask, blob: a, end: true });
    // the ask is closed: a replayed message gets nothing through
    gs.send({ type: "ask_msg", ask, blob: blob() });
    expect((await gs.next("ask_end")).code).toBe("no_ask");
    expect(await hs.none("ask_msg")).toBe(true);
    hs.close();
    gs.close();
    expect(h).toBeTruthy();
  });

  it("the full gate exchange works with the section 1 formats", async () => {
    const password = "hunter";
    const rowSalt = randomBytes(16);
    const h = await registered();
    const hs = await presence(h);
    const rowId = randomBytes(16);
    const sess = await C.generateDhPair();
    const row = await lobbyRow(h, { pw: true, salt: b64uEncode(rowSalt) });
    row.row_id = b64uEncode(rowId);
    row.sess_pub = b64uEncode(sess.pub);
    row.sess_sig = b64uEncode(await C.sign(h.sign.priv, C.lobbySessMessage(rowId, sess.pub)));
    hs.send({ type: "lobby_set", row });
    await hs.next("lobby_ok");

    const g = await registered();
    const gs = await presence(g);
    const listed = (await lobby()).find((r) => r.row_id === row.row_id);
    // guest checks the row's session key against the host identity
    expect(await C.verifySig(b64uExact(listed.sign_pub, 65), b64uExact(listed.sess_sig, 64), C.lobbySessMessage(rowId, b64uExact(listed.sess_pub, 65)))).toBe(true);
    const ask = b64uEncode(randomBytes(16));
    const open = await C.seal(sess.pub, 9, rowId, g.keyId, utf8(JSON.stringify({ t: Date.now(), id: b64uEncode(randomBytes(16)), want: "code" })));
    gs.send({ type: "ask", ask, row: row.row_id, blob: b64uEncode(open) });
    const hq = await hs.next("ask");
    const opened = JSON.parse(new TextDecoder().decode(await C.open(sess.priv, sess.pub, 9, rowId, b64uExact(hq.from, 16), b64uExact(hq.blob, open.length))));
    expect(opened.want).toBe("code");
    // the host answers with a nonce; the guest proves the password
    const nonce = randomBytes(32);
    hs.send({ type: "ask_reply", ask, blob: b64uEncode(randomBytes(64)) });
    await gs.next("ask_reply");
    const kPw = await C.gateKey(password, rowSalt);
    const answer = await C.gateAnswer(kPw, nonce, g.keyId, rowId);
    gs.send({ type: "ask_msg", ask, blob: b64uEncode(answer) });
    const hm = await hs.next("ask_msg");
    const expected = await C.gateAnswer(await C.gateKey(password, rowSalt), nonce, b64uExact(hq.from, 16), rowId);
    expect(b64uExact(hm.blob, 32)).toEqual(expected);
    hs.close();
    gs.close();
  });

  it("gate messages: 10 per guest and party an hour, the 11th closes the ask", async () => {
    const { s: hs, row } = await host({ pw: true, salt: b64uEncode(randomBytes(16)) });
    const g = await registered();
    const gs = await presence(g);
    // 4 an hour per source and party: the guest's other sockets on other networks carry the rest
    g.ip = freshIp();
    const gs2 = await presence(g);
    g.ip = freshIp();
    const gs3 = await presence(g);
    const ask = b64uEncode(randomBytes(16));
    gs.send({ type: "ask", ask, row: row.row_id, blob: blob() });
    await hs.next("ask");
    let passed = 0;
    for (let i = 0; i < 11; i++) {
      await tick(1000); // stay under the frame rate
      [gs, gs2, gs3][Math.floor(i / 4)].send({ type: "ask_msg", ask, blob: blob(32) });
      try {
        await hs.next("ask_msg", 500);
        passed++;
      } catch {
        break;
      }
    }
    expect(passed).toBe(10);
    hs.close();
    for (const s of [gs, gs2, gs3]) s.close();
  }, 30_000);

  it("asks: 10 per guest an hour; unknown rows and own rows are refused", async () => {
    const { h, s: hs, row } = await host();
    const others = [await host(), await host()]; // 4 an hour per source and host: the guest asks three hosts
    hs.send({ type: "ask", ask: b64uEncode(randomBytes(16)), row: row.row_id, blob: blob() });
    expect((await hs.next("ask_end")).code).toBe("own_row");
    const g = await registered();
    const gs = await presence(g);
    gs.send({ type: "ask", ask: b64uEncode(randomBytes(16)), row: b64uEncode(randomBytes(16)), blob: blob() });
    expect((await gs.next("ask_end")).code).toBe("no_row");
    let ok = 0;
    const hosts = [{ s: hs, row }, ...others];
    for (let i = 0; i < 11; i++) {
      await tick(1000);
      const t = hosts[i % 3];
      gs.send({ type: "ask", ask: b64uEncode(randomBytes(16)), row: t.row.row_id, blob: blob() });
      try {
        await t.s.next("ask", 400);
        ok++;
      } catch {
        expect((await gs.next("ask_end")).code).toBe("ask_limit");
        break;
      }
    }
    expect(ok).toBe(10);
    for (const t of hosts) t.s.close();
    gs.close();
    expect(h).toBeTruthy();
  }, 30_000);

  it("a host leaving ends its open asks", async () => {
    const { s: hs, row } = await host();
    const g = await registered();
    const gs = await presence(g);
    const ask = b64uEncode(randomBytes(16));
    gs.send({ type: "ask", ask, row: row.row_id, blob: blob() });
    await hs.next("ask");
    hs.close();
    expect((await gs.next("ask_end")).code).toBe("gone");
    gs.close();
  });
});

export { exports };
