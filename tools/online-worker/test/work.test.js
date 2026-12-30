// Registration work (PROTOCOL.md 1.13, 2.3 register): a new identity brings a proof of work for its key id and the UTC
// day; a registered one needs none; the day's ceiling stays behind it. The suite runs with a floor of 4 bits
// (NW_POW_BITS in vitest.config.js); the real numbers are checked as constants.
import { describe, it, expect } from "vitest";
import { env } from "cloudflare:workers";
import worker from "../src/index.js";
import * as L from "../src/limits.js";
import { workBase, workNeed, workDayOk, workDay } from "../src/work.js";
import { newIdentity, registered, registerCall, regBody, solve, call, sigHeader, hub, b64uEncode, utf8, C, freshIp } from "./helpers.js";
import { u64be } from "../src/bytes.js";

const DAY = 86_400_000;
const FLOOR = 4;
const today = () => workDay(Date.now());

// A counter whose work for `keyId` has between `min` and `max` zero bits.
async function counterWith(keyId, day, min, max = 256) {
  for (let i = 0; ; i++) {
    const bits = await C.workBits(keyId, day, u64be(i));
    if (bits >= min && bits <= max) return u64be(i);
  }
}

const stored = async (ident) => (await hub().testHook("sql", `SELECT COUNT(*) AS n FROM ids WHERE key_id = '${ident.key}'`))[0].n;

describe("registration work: the numbers", () => {
  it("the floor is 18 bits and only a dev Worker takes another", () => {
    expect(L.POW_BITS).toBe(18);
    expect(workBase({})).toBe(18);
    expect(workBase({ NW_POW_BITS: "4" })).toBe(18); // without NW_DEV the variable is ignored
    expect(workBase({ NW_DEV: "1" })).toBe(18);
    expect(workBase({ NW_DEV: "1", NW_POW_BITS: "4" })).toBe(4);
    expect(workBase({ NW_DEV: "1", NW_POW_BITS: "99" })).toBe(L.POW_BITS_MAX);
    expect(workBase({ NW_DEV: "1", NW_POW_BITS: "-1" })).toBe(18);
    expect(workBase(env)).toBe(FLOOR);
  });

  it("the bits rise with the identities made that day and stop at what launchers accept", () => {
    const need = (n) => workNeed(L.POW_BITS, n);
    expect([0, 249, 250, 499, 500, 999, 1000, 1499, 1500, 1749, 1750, 1999].map(need)).toEqual([18, 18, 20, 20, 22, 22, 24, 24, 26, 26, 28, 28]);
    expect(workNeed(30, 1750)).toBe(L.POW_BITS_MAX);
    expect(L.POW_BITS + L.POW_STEPS.at(-1)[1]).toBeLessThanOrEqual(L.POW_BITS_MAX);
    expect(L.POW_STEPS.at(-1)[0]).toBeLessThan(L.REG_PER_DAY_ALL);
  });

  it("work counts for its UTC day, and for ten minutes into the next", () => {
    const d = 20797;
    const start = d * DAY;
    expect(workDayOk(d, start)).toBe(true);
    expect(workDayOk(d, start + DAY - 1)).toBe(true); // 23:59:59.999
    expect(workDayOk(d, start + DAY)).toBe(true); // 00:00:00 of the next day
    expect(workDayOk(d, start + DAY + L.POW_DAY_GRACE_MS - 1)).toBe(true);
    expect(workDayOk(d, start + DAY + L.POW_DAY_GRACE_MS)).toBe(false);
    expect(workDayOk(d, start - 1)).toBe(false); // work for tomorrow
    expect(workDayOk(d - 2, start + 1)).toBe(false);
    expect(workDayOk(d + 1, start + DAY - 1)).toBe(false);
  });

  it("zero bits are counted from the first byte", () => {
    expect(C.zeroBits(new Uint8Array([0x80, 0]))).toBe(0);
    expect(C.zeroBits(new Uint8Array([0x01, 0xff]))).toBe(7);
    expect(C.zeroBits(new Uint8Array([0, 0, 0x20]))).toBe(18);
    expect(C.zeroBits(new Uint8Array(32))).toBe(256);
  });
});

describe("registration work: the route", () => {
  it("a new key without work is told what to bring and nothing is stored; with it, it registers", async () => {
    const a = await newIdentity();
    const before = (await hub().testHook("state")).nonces;
    const r = await call(a, "/v1/id/register", regBody(a));
    expect([r.status, r.json]).toEqual([428, { error: "pow_required", pow: { bits: FLOOR, day: today() } }]);
    expect(await stored(a)).toBe(0);
    expect((await hub().testHook("state")).nonces).toBe(before);
    expect((await call(a, "/v1/friends/list", {})).json.error).toBe("not_registered");
    const ok = await call(a, "/v1/id/register", regBody(a, await solve(a, r.json.pow)));
    expect([ok.status, ok.json.existing, ok.json.code]).toEqual([201, false, await C.friendCode(a.sign.pub)]);
    expect(await stored(a)).toBe(1);
  });

  it("a registered key needs no work: register again, and every other call, as before", async () => {
    const a = await registered();
    const again = await call(a, "/v1/id/register", regBody(a));
    expect([again.status, again.json.existing, again.json.code]).toEqual([200, true, a.code]);
    expect((await call(a, "/v1/friends/list", {})).status).toBe(200);
    // also on a day that already asks more, and past the day's ceiling
    await hub().testHook("regCount", L.REG_PER_DAY_ALL);
    try {
      const full = await call(a, "/v1/id/register", regBody(a));
      expect([full.status, full.json.existing]).toEqual([200, true]);
    } finally {
      await hub().testHook("regCount", null);
    }
  });

  it("work for another day is refused", async () => {
    const a = await newIdentity();
    // Yesterday's still counts for the first minutes of a UTC day (POW_DAY_GRACE_MS), so it is asked only after them.
    const early = Date.now() % 86_400_000 < L.POW_DAY_GRACE_MS + 60_000;
    for (const day of [early ? today() - 2 : today() - 1, today() + 1, today() - 400, 0]) {
      const r = await call(a, "/v1/id/register", regBody(a, await solve(a, { bits: FLOOR, day })));
      expect([day, r.status, r.json]).toEqual([day, 428, { error: "pow_required", pow: { bits: FLOOR, day: today() } }]);
    }
    expect(await stored(a)).toBe(0);
  });

  it("work for another key is refused", async () => {
    const a = await newIdentity();
    const b = await newIdentity();
    // good for a, worth nothing for b
    let n;
    for (let i = 0; ; i++) {
      n = u64be(i);
      if ((await C.workBits(a.keyId, today(), n)) >= FLOOR && (await C.workBits(b.keyId, today(), n)) < FLOOR) break;
    }
    const r = await call(b, "/v1/id/register", regBody(b, { day: today(), n }));
    expect([r.status, r.json.error]).toEqual([428, "pow_required"]);
    expect(await stored(b)).toBe(0);
    expect((await call(a, "/v1/id/register", regBody(a, { day: today(), n }))).status).toBe(201);
  });

  it("too little work is refused by the Worker before any signature check or Hub call", async () => {
    const a = await newIdentity();
    const weak = await counterWith(a.keyId, today(), 0, FLOOR - 1);
    const body = utf8(JSON.stringify(regBody(a, { day: today(), n: weak })));
    const before = await hub().devCounters();
    // a signature that does not verify: the work is judged first
    const bad = await sigHeader(a, "POST", "/v1/id/register", body, { mutate: (sig) => (sig[3] ^= 1, sig) });
    const init = (headers) => ({ method: "POST", headers: { "content-type": "application/json", "NW-Dev-IP": a.ip, ...headers }, body });
    const ctx = { waitUntil() {}, passThroughOnException() {} };
    const r = await worker.fetch(new Request("https://api.test/v1/id/register", init(bad)), env, ctx);
    expect([r.status, await r.json()]).toEqual([428, { error: "pow_required", pow: { bits: FLOOR, day: today() } }]);
    expect((await hub().devCounters()).rpc).toBe(before.rpc);
    // enough work with the same bad signature gets as far as the signature
    const good = utf8(JSON.stringify(regBody(a, await solve(a, { bits: FLOOR, day: today() }))));
    const bad2 = await sigHeader(a, "POST", "/v1/id/register", good, { mutate: (sig) => (sig[3] ^= 1, sig) });
    const r2 = await worker.fetch(new Request("https://api.test/v1/id/register", { ...init(bad2), body: good }), env, ctx);
    expect([r2.status, (await r2.json()).error]).toEqual([401, "bad_sig"]);
    // a Worker with a higher floor refuses what the suite's floor lets through
    const mid = await counterWith(a.keyId, today(), FLOOR, 9);
    const midBody = utf8(JSON.stringify(regBody(a, { day: today(), n: mid })));
    const h = await sigHeader(a, "POST", "/v1/id/register", midBody);
    const r3 = await worker.fetch(new Request("https://api.test/v1/id/register", { ...init(h), body: midBody }), { ...env, NW_POW_BITS: "10" }, ctx);
    expect([r3.status, (await r3.json()).pow.bits]).toEqual([428, 10]);
    expect(await stored(a)).toBe(0);
  });

  it("a malformed work field is a schema error", async () => {
    const a = await newIdentity();
    const base = regBody(a);
    for (const pow of [{}, { day: today() }, { n: "AAAAAAAAAAA" }, { day: "1", n: "AAAAAAAAAAA" }, { day: -1, n: "AAAAAAAAAAA" }, { day: 2 ** 32, n: "AAAAAAAAAAA" },
      { day: today(), n: "AAAA" }, { day: today(), n: "AAAAAAAAAAA", bits: 30 }, "x", null, []]) {
      const r = await call(a, "/v1/id/register", { ...base, pow });
      expect([JSON.stringify(pow), r.status]).toEqual([JSON.stringify(pow), 400]);
    }
  });

  it("the Hub asks more as the day fills, and the refusal names it", async () => {
    await hub().testHook("regCount", 250);
    try {
      const a = await newIdentity();
      const first = await call(a, "/v1/id/register", regBody(a));
      expect(first.json.pow).toEqual({ bits: FLOOR + 2, day: today() });
      // work that passes the Worker's floor but not today's count
      const short = await counterWith(a.keyId, today(), FLOOR, FLOOR + 1);
      const r = await call(a, "/v1/id/register", regBody(a, { day: today(), n: short }));
      expect([r.status, r.json]).toEqual([428, { error: "pow_required", pow: { bits: FLOOR + 2, day: today() } }]);
      expect(await stored(a)).toBe(0);
      expect((await call(a, "/v1/id/register", regBody(a, await solve(a, r.json.pow)))).status).toBe(201);
      for (const [count, more] of [[500, 4], [1000, 6], [1500, 8], [1750, 10]]) {
        await hub().testHook("regCount", count);
        const b = await newIdentity();
        expect((await call(b, "/v1/id/register", regBody(b))).json.pow.bits).toBe(FLOOR + more);
      }
      // a launcher's loop ends registered whatever the count says
      const c = await newIdentity();
      expect((await registerCall(c)).status).toBe(201);
    } finally {
      await hub().testHook("regCount", null);
    }
  });

  it("the day's ceiling and the per-source limit still hold, work or not", async () => {
    await hub().testHook("regCount", L.REG_PER_DAY_ALL - 1);
    try {
      await registered(); // the last place of the day
      const late = await newIdentity();
      const none = await call(late, "/v1/id/register", regBody(late));
      expect([none.status, none.json.error]).toEqual([429, "register_limit"]);
      const withWork = await call(late, "/v1/id/register", regBody(late, await solve(late, { bits: FLOOR + 10, day: today() })));
      expect([withWork.status, withWork.json.error]).toEqual([429, "register_limit"]);
      expect(await stored(late)).toBe(0);
    } finally {
      await hub().testHook("regCount", null);
    }
    const ip = freshIp();
    for (let i = 0; i < L.REG_PER_IP_DAY; i++) await registered(ip);
    const sixth = await newIdentity(ip);
    const r = await call(sixth, "/v1/id/register", regBody(sixth, await solve(sixth, { bits: FLOOR, day: today() })));
    expect([r.status, r.json.error]).toEqual([429, "register_limit"]);
  });

  it("the day boundary: work made at 23:59:59 registers just after midnight, not ten minutes later", async () => {
    const midnight = (today() + 1) * DAY;
    const at = (ms) => hub().testHook("clock", ms - Date.now());
    try {
      await at(midnight - 1000); // 23:59:59 on the Hub's clock
      const a = await newIdentity();
      const b = await newIdentity();
      const asked = (await call(a, "/v1/id/register", regBody(a))).json.pow;
      expect(asked.day).toBe(today());
      const workA = await solve(a, asked);
      const workB = await solve(b, asked);
      await at(midnight + 1000); // 00:00:01: yesterday's work still counts
      const r = await call(a, "/v1/id/register", regBody(a, workA));
      expect(r.status).toBe(201);
      await at(midnight + L.POW_DAY_GRACE_MS + 1000); // 00:10:01: it does not, and the refusal names the new day
      const late = await call(b, "/v1/id/register", regBody(b, workB));
      expect([late.status, late.json]).toEqual([428, { error: "pow_required", pow: { bits: FLOOR, day: today() + 1 } }]);
      expect((await call(b, "/v1/id/register", regBody(b, await solve(b, late.json.pow)))).status).toBe(201);
    } finally {
      await hub().testHook("clock", 0);
    }
  });

  it("the same work sent twice registers one identity", async () => {
    const a = await newIdentity();
    const work = await solve(a, { bits: FLOOR, day: today() });
    expect((await call(a, "/v1/id/register", regBody(a, work))).status).toBe(201);
    const again = await call(a, "/v1/id/register", regBody(a, work));
    expect([again.status, again.json.existing]).toEqual([200, true]);
    expect(await stored(a)).toBe(1);
  });
});
