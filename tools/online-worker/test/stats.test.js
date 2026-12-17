import { describe, it, expect } from "vitest";
import { env } from "cloudflare:workers";
import { evictDurableObject } from "cloudflare:test";
import worker from "../src/index.js";
import { isoWeek, hllPos, hllEstimate } from "../src/stats.js";
import { hub, raw, freshIp, registered, presence } from "./helpers.js";

const TOKEN = env.STATS_TOKEN; // test-only value from vitest.config.js
const DAY = 86_400_000;
const MON = Date.UTC(2031, 0, 6, 10); // Monday 6 Jan 2031, 10:00 UTC (ISO week 2031-W02)

const auth = (token = TOKEN) => ({ authorization: `Bearer ${token}`, "NW-Dev-IP": freshIp() });
const getStats = async () => {
  const r = await raw("/v1/stats", { headers: auth() });
  expect(r.status).toBe(200);
  return r.json;
};
const sql = async (q) => hub().testHook("sql", q);
// Moves the Hub's clock so that its "now" is about `ms` (real time keeps running from there).
const at = async (ms) => hub().testHook("clock", ms - Date.now());

async function onlineBecomes(n) {
  const end = Date.now() + 3000;
  let s;
  do {
    s = await getStats();
    if (s.online_now === n) return s;
    await new Promise((r) => setTimeout(r, 50));
  } while (Date.now() < end);
  return s;
}

async function closeAll(...socks) {
  for (const s of socks) s.close();
  return onlineBecomes(0);
}

describe("stats access", () => {
  it("answers 404, no-store, without the right token", async () => {
    const unknown = await raw("/v1/nothing-here", { headers: { "NW-Dev-IP": freshIp() } });
    for (const headers of [
      { "NW-Dev-IP": freshIp() },
      auth("wrong-token-wrong-token-wrong-token-0000"),
      auth(TOKEN + "x"),
      auth(TOKEN.slice(0, -1)),
      { authorization: `Basic ${TOKEN}`, "NW-Dev-IP": freshIp() },
      { authorization: `Bearer  ${TOKEN}`, "NW-Dev-IP": freshIp() },
    ]) {
      const r = await raw("/v1/stats", { headers });
      expect(r.status).toBe(404);
      expect(r.text).toBe(unknown.text);
      expect(r.headers.get("cache-control")).toBe("no-store");
    }
  });

  it("answers the statistics with the right token", async () => {
    const r = await raw("/v1/stats", { headers: auth() });
    expect(r.status).toBe(200);
    expect(r.headers.get("cache-control")).toBe("no-store");
    expect(Object.keys(r.json).sort()).toEqual(
      ["days", "max_daily_players", "max_online", "max_weekly_players", "online_now", "server_ms", "weeks"].sort(),
    );
    expect(r.json.days).toHaveLength(30);
    expect(r.json.weeks).toHaveLength(12);
    expect(Object.keys(r.json.days[0]).sort()).toEqual(["day", "joins", "peak_online", "players"]);
  });

  it("is off (404) when no secret or a short one is configured", async () => {
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    for (const secret of [undefined, "", "short-token"]) {
      const req = new Request("https://api.test/v1/stats", { headers: { authorization: `Bearer ${secret ?? TOKEN}` } });
      const r = await worker.fetch(req, { ...env, STATS_TOKEN: secret }, ctx);
      expect(r.status).toBe(404);
      expect(await r.json()).toEqual({ error: "not_found" });
    }
  });

  it("also opens with the clinic's own token STATS_TOKEN_IOSEFKA, alone or beside the owner's", async () => {
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    const clinic = "iosefka-test-token-0123456789abcdefghij";
    const get = (tok, e) => worker.fetch(new Request("https://api.test/v1/stats", { headers: { authorization: `Bearer ${tok}` } }), e, ctx);
    expect((await get(clinic, { ...env, STATS_TOKEN_IOSEFKA: clinic })).status).toBe(200);
    expect((await get(TOKEN, { ...env, STATS_TOKEN_IOSEFKA: clinic })).status).toBe(200);
    expect((await get(clinic, { ...env, STATS_TOKEN: undefined, STATS_TOKEN_IOSEFKA: clinic })).status).toBe(200);
    expect((await get(TOKEN, { ...env, STATS_TOKEN: undefined, STATS_TOKEN_IOSEFKA: clinic })).status).toBe(404);
    expect((await get(clinic, env)).status).toBe(404); // not configured: the clinic's token opens nothing
    expect((await get("short-token", { ...env, STATS_TOKEN_IOSEFKA: "short-token" })).status).toBe(404);
  });

  it("is off (404) without the player-counting secret STATS_SALT_KEY, even with the right token", async () => {
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    for (const salt of [undefined, "", "short-salt"]) {
      const req = new Request("https://api.test/v1/stats", { headers: { authorization: `Bearer ${TOKEN}` } });
      const r = await worker.fetch(req, { ...env, STATS_SALT_KEY: salt }, ctx);
      expect(r.status).toBe(404);
    }
  });

  it("keeps the old and other forms closed", async () => {
    expect((await raw("/v1/stats/joins", { headers: auth() })).status).toBe(404);
    expect((await raw("/v1/stats?x=1", { headers: auth() })).status).toBe(404);
    expect((await raw("/v1/stats", { method: "POST", headers: auth() })).status).toBe(404);
  });
});

describe("sketch", () => {
  it("estimates distinct players closely and ignores repeats", async () => {
    const key = await crypto.subtle.importKey("raw", new Uint8Array(32).fill(7), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
    const regs = new Uint8Array(16384);
    const add = async (i) => {
      const { idx, rank } = hllPos(await crypto.subtle.sign("HMAC", key, new Uint8Array([i & 255, i >> 8, 1, 2])));
      regs[idx] = Math.max(regs[idx], rank);
    };
    expect(hllEstimate(regs)).toBe(0);
    for (let i = 0; i < 3; i++) await add(i);
    expect(hllEstimate(regs)).toBe(3);
    for (let i = 0; i < 3; i++) await add(i);
    expect(hllEstimate(regs)).toBe(3);
    for (let i = 3; i < 5000; i++) await add(i);
    expect(Math.abs(hllEstimate(regs) - 5000)).toBeLessThan(100); // ~0.8 % standard error
  });
});

describe("ISO weeks", () => {
  it("matches known dates", () => {
    expect(isoWeek(Date.UTC(2026, 11, 10))).toBe("2026-W50");
    expect(isoWeek(Date.UTC(2021, 0, 1))).toBe("2020-W53");
    expect(isoWeek(Date.UTC(2024, 11, 30))).toBe("2025-W01");
    expect(isoWeek(Date.UTC(2031, 0, 5, 23, 59))).toBe("2031-W01");
    expect(isoWeek(MON)).toBe("2031-W02");
  });
});

describe("players", () => {
  it("counts online identities once, whatever their sockets", async () => {
    await at(MON - 30 * DAY);
    const base = (await getStats()).online_now;
    expect(base).toBe(0);
    const a = await registered();
    const b = await registered();
    const a1 = await presence(a);
    expect((await onlineBecomes(1)).online_now).toBe(1);
    const a2 = await presence(a);
    expect((await getStats()).online_now).toBe(1);
    const b1 = await presence(b);
    let s = await onlineBecomes(2);
    expect(s.online_now).toBe(2);
    expect(s.days.at(-1).peak_online).toBe(2);
    b1.close();
    s = await onlineBecomes(1);
    expect(s.online_now).toBe(1);
    expect(s.days.at(-1).peak_online).toBe(2);
    expect(s.max_online.online).toBeGreaterThanOrEqual(2);
    a1.close();
    s = await onlineBecomes(1);
    await closeAll(a2);
  });

  it("counts a player once per day and once per week across reconnects, and rolls days and weeks over", async () => {
    await at(MON);
    const a = await registered();
    const b = await registered();
    const c0 = await hub().devCounters();
    let s1 = await presence(a);
    await closeAll(s1);
    const c1 = await hub().devCounters();
    expect(c1.stat_writes - c0.stat_writes).toBe(1); // one statement
    expect(c1.stat_rows - c0.stat_rows).toBe(2); // the day's and the week's sketch rows
    s1 = await presence(a);
    await closeAll(s1);
    const c2 = await hub().devCounters();
    expect([c2.stat_writes, c2.stat_rows]).toEqual([c1.stat_writes, c1.stat_rows]); // counted in memory: no statement
    s1 = await presence(b);
    let s = await closeAll(s1);
    expect(s.days.at(-1)).toMatchObject({ day: "2031-01-06", players: 2 });
    expect(s.weeks.at(-1)).toEqual({ week: "2031-W02", players: 2 });
    const sk0 = await sql("SELECT period, length(regs) AS n FROM period_sketch ORDER BY period");
    expect(sk0).toEqual([
      { period: "d:2031-01-06", n: 16384 },
      { period: "w:2031-W02", n: 16384 },
    ]);

    // A restart forgets the memory: the repeat sets no register higher, so nothing is written.
    await evictDurableObject(hub());
    await at(MON + 60_000);
    s1 = await presence(a);
    s = await closeAll(s1);
    expect(await hub().devCounters()).toMatchObject({ stat_writes: 0, stat_rows: 0 });
    expect(s.days.at(-1).players).toBe(2);

    // Tuesday: Monday closes into the totals and its sketch is deleted; the week runs on.
    await at(MON + DAY);
    s1 = await presence(a);
    s = await closeAll(s1);
    expect(s.days.at(-2)).toMatchObject({ day: "2031-01-06", players: 2 });
    expect(s.days.at(-1)).toMatchObject({ day: "2031-01-07", players: 1 });
    expect(s.weeks.at(-1)).toEqual({ week: "2031-W02", players: 2 });
    expect(await sql("SELECT period FROM period_sketch ORDER BY period")).toEqual([{ period: "d:2031-01-07" }, { period: "w:2031-W02" }]);
    expect(await sql("SELECT day, players FROM daystats WHERE day = '2031-01-06'")).toEqual([{ day: "2031-01-06", players: 2 }]);
    // the week's sketch: two registers set, nothing else
    const regs = new Uint8Array((await sql("SELECT regs FROM period_sketch WHERE period = 'w:2031-W02'"))[0].regs);
    expect(regs.filter((r) => r > 0).length).toBe(2);

    // Next Monday: the week closes the same way.
    await at(MON + 7 * DAY);
    s1 = await presence(b);
    s = await closeAll(s1);
    expect(await sql("SELECT period FROM period_sketch ORDER BY period")).toEqual([{ period: "d:2031-01-13" }, { period: "w:2031-W03" }]);
    expect(await sql("SELECT week, players FROM weekstats WHERE week = '2031-W02'")).toEqual([{ week: "2031-W02", players: 2 }]);
    expect(s.weeks.slice(-2)).toEqual([
      { week: "2031-W02", players: 2 },
      { week: "2031-W03", players: 1 },
    ]);
    expect(s.days.slice(-8).map((d) => d.players)).toEqual([2, 1, 0, 0, 0, 0, 0, 1]);
    expect(s.max_daily_players).toEqual({ day: "2031-01-06", players: 2 });
    expect(s.max_weekly_players).toEqual({ week: "2031-W02", players: 2 });

    // The totals hold counts only.
    const cols = async (t) => (await sql(`PRAGMA table_info(${t})`)).map((c) => c.name);
    expect(await cols("daystats")).toEqual(["day", "players", "peak_online"]);
    expect(await cols("weekstats")).toEqual(["week", "players"]);

    // What storage holds for statistics after the periods closed: counts, the open periods' sketches (16 KiB of
    // registers each, no key id, no salt, no per-player row); the old salt and hash tables are gone.
    const tables = (await sql("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name"))
      .map((r) => r.name)
      .filter((n) => !n.startsWith("_cf") && !n.startsWith("sqlite"));
    expect(tables).toEqual(["addrkey", "blocks", "broadcast", "daystats", "edges", "ids", "joinstats", "period_sketch", "reqs", "stats_meta", "weekstats"]);
    // addrkey: one random key for the sockets' address tags, no address
    expect(await cols("addrkey")).toEqual(["k"]);
    const keys = await sql("SELECT k FROM addrkey");
    expect(keys.length).toBe(1);
    expect(new Uint8Array(keys[0].k).length).toBe(32);
    expect(await cols("period_sketch")).toEqual(["period", "regs"]);
    for (const r of await sql("SELECT regs FROM period_sketch")) {
      const bytes = new Uint8Array(r.regs);
      expect(bytes.length).toBe(16384);
      expect(Math.max(...bytes)).toBeLessThanOrEqual(65); // ranks only
      expect(bytes.filter((x) => x > 0).length).toBeLessThanOrEqual(2);
    }
    expect((await sql("SELECT COUNT(*) AS n FROM period_sketch WHERE period IN ('d:2031-01-06', 'd:2031-01-07', 'w:2031-W02')"))[0].n).toBe(0);
  });

  it("counts a player online across midnight for the new day, and keeps the all-time highs", async () => {
    const t = MON + 21 * DAY; // Monday 27 Jan 2031
    await at(t);
    const ids = [];
    for (let i = 0; i < 3; i++) ids.push(await registered());
    const socks = [];
    for (const id of ids) socks.push(await presence(id));
    let s = await onlineBecomes(3);
    expect(s.days.at(-1)).toMatchObject({ players: 3, peak_online: 3 });
    expect(s.max_daily_players).toEqual({ day: "2031-01-27", players: 3 });
    expect(s.max_online).toEqual({ day: "2031-01-27", online: 3 });
    socks.pop().close();
    socks.pop().close();
    await onlineBecomes(1);
    await at(t + DAY); // the remaining player is still online on Tuesday
    s = await getStats();
    expect(s.days.at(-1)).toMatchObject({ day: "2031-01-28", players: 1, peak_online: 1 });
    expect(s.days.at(-2)).toMatchObject({ day: "2031-01-27", players: 3, peak_online: 3 });
    expect(s.weeks.at(-1)).toEqual({ week: "2031-W05", players: 3 });
    expect(s.max_daily_players).toEqual({ day: "2031-01-27", players: 3 });
    expect(s.max_online).toEqual({ day: "2031-01-27", online: 3 });
    expect(s.max_weekly_players).toEqual({ week: "2031-W05", players: 3 });
    await closeAll(...socks);
  });
});
