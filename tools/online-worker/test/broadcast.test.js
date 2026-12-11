// Owner broadcasts (PROTOCOL 12): POST /v1/admin/broadcast and the presence frame "broadcast".
import { describe, it, expect, afterEach } from "vitest";
import { env } from "cloudflare:workers";
import { evictDurableObject } from "cloudflare:test";
import { hub, raw, freshIp, registered, presence, b64uEncode, b64uExact, randomBytes, utf8 } from "./helpers.js";
import { signedBytes, MAX_LIFE_MS } from "../src/broadcast.js";
import { makeBroadcast, sign, cleanText } from "../scripts/broadcast-sign.mjs";

const TOKEN = env.BROADCAST_TOKEN; // test-only value from vitest.config.js
const HOUR = 3_600_000;
const seedOf = async (label) => new Uint8Array(await crypto.subtle.digest("SHA-256", utf8(label)));
const SEED = await seedOf("nw-vector-key/BC_sign"); // its public key is NW_BROADCAST_TEST_PUB
const OTHER = await seedOf("nw-vector-key/BC_other");

const send = (body, { token = TOKEN, ctype = "application/json", headers = {} } = {}) =>
  raw("/v1/admin/broadcast", {
    method: "POST",
    headers: { ...(ctype ? { "content-type": ctype } : {}), ...(token ? { authorization: `Bearer ${token}` } : {}), "NW-Dev-IP": freshIp(), ...headers },
    body: typeof body === "string" ? body : JSON.stringify(body),
  });

// A broadcast signed over whatever fields it is given (the rules are not applied here), for refusals.
async function signedAs(seed, f) {
  const id = randomBytes(16);
  const sig = await sign(seed, signedBytes(id, f.text, f.issued_ms, f.expires_ms, f.level));
  return { id: b64uEncode(id), ...f, sig: b64uEncode(sig) };
}
const fields = (over = {}) => ({ text: "Worker maintenance at 20:00 UTC", issued_ms: Date.now(), expires_ms: Date.now() + HOUR, level: "info", ...over });

afterEach(async () => {
  await hub().testHook("clock", 0);
  await send({ clear: true });
});

describe("admin/broadcast access", () => {
  it("answers exactly like an unknown route without the right token, and calls no object", async () => {
    const unknown = await raw("/v1/nothing-here", { method: "POST", headers: { "NW-Dev-IP": freshIp() } });
    const before = (await hub().devCounters()).rpc;
    const good = await makeBroadcast(SEED, { text: "hello" });
    for (const opts of [
      { token: null },
      { token: "wrong-token-wrong-token-wrong-token-0000" },
      { token: TOKEN + "x" },
      { token: TOKEN.slice(0, -1) },
      { token: null, headers: { authorization: `Basic ${TOKEN}` } },
      { token: null, headers: { authorization: `Bearer  ${TOKEN}` } },
    ]) {
      const r = await send(good, opts);
      expect(r.status).toBe(404);
      expect(r.text).toBe(unknown.text);
    }
    expect((await hub().devCounters()).rpc).toBe(before);
    // GET on the route is an unknown route too
    expect((await raw("/v1/admin/broadcast", { headers: { authorization: `Bearer ${TOKEN}`, "NW-Dev-IP": freshIp() } })).status).toBe(404);
  });
});

describe("admin/broadcast refusals (before the Hub)", () => {
  const refused = async (body, status, error, field) => {
    const before = (await hub().devCounters()).rpc;
    const r = await send(body);
    expect(r.status).toBe(status);
    expect(r.json.error).toBe(error);
    if (field) expect(r.json.field).toBe(field);
    expect((await hub().devCounters()).rpc).toBe(before);
  };

  it("a bad signature: a flipped bit, another key, or a changed field", async () => {
    const good = await makeBroadcast(SEED, { text: "Beta 4 is out" });
    const bad = b64uExact(good.sig, 64);
    bad[5] ^= 1;
    const flipped = { ...good, sig: b64uEncode(bad) };
    await refused(flipped, 400, "bad_field", "sig");
    await refused(await makeBroadcast(OTHER, { text: "Beta 4 is out" }), 400, "bad_field", "sig");
    await refused({ ...good, text: "Beta 5 is out" }, 400, "bad_field", "sig");
    await refused({ ...good, level: "warning" }, 400, "bad_field", "sig");
    await refused({ ...good, expires_ms: good.expires_ms + 1 }, 400, "bad_field", "sig");
  });

  it("text over the limits or not plain, even when signed", async () => {
    await refused(await signedAs(SEED, fields({ text: "x".repeat(281) })), 400, "bad_field", "text");
    await refused(await signedAs(SEED, fields({ text: "a\nb\nc\nd" })), 400, "bad_field", "text");
    for (const bad of ["tab\there", "cr\r\nlf", "bidi \u202e reversed", "zero\u200bwidth", "nul\u0000", "sep\u2028x", "lone \ud800", " \n ", ""]) {
      await refused(await signedAs(SEED, fields({ text: bad })), 400, "bad_field", "text");
    }
    // 280 code points (emoji: 560 UTF-16 units) and 3 lines are fine
    expect((await send(await signedAs(SEED, fields({ text: "\u{1F56F}".repeat(280) })))).status).toBe(200);
    expect((await send(await signedAs(SEED, fields({ text: "one\ntwo\nthree" })))).status).toBe(200);
  });

  it("expired, too long a life, issued in the future; shape", async () => {
    const now = Date.now();
    await refused(await signedAs(SEED, fields({ issued_ms: now - 2 * HOUR, expires_ms: now - HOUR })), 400, "expired");
    await refused(await signedAs(SEED, fields({ issued_ms: now, expires_ms: now + MAX_LIFE_MS + 1 })), 400, "bad_field", "expires_ms");
    await refused(await signedAs(SEED, fields({ issued_ms: now, expires_ms: now })), 400, "bad_field", "expires_ms");
    await refused(await signedAs(SEED, fields({ issued_ms: now + HOUR, expires_ms: now + 2 * HOUR })), 400, "bad_field", "issued_ms");
    const good = await makeBroadcast(SEED, { text: "hi" });
    await refused({ ...good, extra: 1 }, 400, "unknown_key");
    await refused({ ...good, level: "alarm" }, 400, "bad_field", "level");
    await refused({ clear: false }, 400, "bad_field", "clear");
    await refused("[1]", 400, "bad_json");
    const r = await send(good, { ctype: "text/plain" });
    expect(r.status).toBe(415);
  });
});

describe("broadcast frame (PROTOCOL 12)", () => {
  it("set: every live socket gets it once; a new socket gets it after ready, also after an eviction", async () => {
    const a = await presence(await registered());
    const msg = await makeBroadcast(SEED, { text: cleanText("  The relay server is down for an hour.\r\n\tSorry!  \n\n"), level: "warning" });
    expect(msg.text).toBe("The relay server is down for an hour.\nSorry!");
    const r = await send(msg);
    expect(r.status).toBe(200);
    expect(r.json.sent).toBeGreaterThanOrEqual(1);
    expect((await a.next("broadcast")).msg).toEqual(msg);
    expect(await a.none("broadcast")).toBe(true);

    const b = await presence(await registered());
    expect((await b.next("broadcast")).msg).toEqual(msg);
    b.close();

    // durable: an evicted Hub still has it (sockets of the old instance are gone)
    a.close();
    await evictDurableObject(hub());
    const c = await presence(await registered());
    expect((await c.next("broadcast")).msg).toEqual(msg);
    c.close();
  });

  it("a newer one replaces it; clear tells live sockets and new ones get nothing", async () => {
    const first = await makeBroadcast(SEED, { text: "first" });
    expect((await send(first)).status).toBe(200);
    const a = await presence(await registered());
    expect((await a.next("broadcast")).msg).toEqual(first);
    const second = await makeBroadcast(SEED, { text: "second" });
    expect((await send(second)).status).toBe(200);
    expect((await a.next("broadcast")).msg).toEqual(second);

    const r = await send({ clear: true });
    expect(r.status).toBe(200);
    expect((await a.next("broadcast")).msg).toBe(null);
    const b = await presence(await registered());
    expect(await b.none("broadcast")).toBe(true);
    // clearing again: nothing to tell
    expect((await send("", { ctype: null })).json).toEqual({ sent: 0 });
    expect(await a.none("broadcast")).toBe(true);
    a.close();
    b.close();
  });

  it("an expired broadcast is not handed to new sockets", async () => {
    expect((await send(await makeBroadcast(SEED, { text: "short", lifeMs: HOUR }))).status).toBe(200);
    await hub().testHook("clock", HOUR + 1000);
    const a = await presence(await registered());
    expect(await a.none("broadcast")).toBe(true);
    a.close();
  });
});
