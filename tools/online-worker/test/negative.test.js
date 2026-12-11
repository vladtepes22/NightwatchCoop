// friends-security.md 5 "Negative (Worker)": input and signature cases.
import { describe, it, expect } from "vitest";
import { registered, call, post, raw, b64uEncode, randomBytes, utf8, C, freshIp, blob } from "./helpers.js";

const mbox = () => b64uEncode(randomBytes(16));
const okPut = () => ({ mbox: mbox(), to: "host", blob: blob() });

async function doCalls() {
  return (await raw("/v1/dev/counters")).json.do_calls;
}
const sum = (o) => Object.values(o).reduce((a, b) => a + b, 0);

describe("input checks before any Durable Object call", () => {
  it("refuses a body over the cap by its length", async () => {
    const before = sum(await doCalls());
    const r = await post("/v1/mbox/put", JSON.stringify({ ...okPut(), pad: "x".repeat(5000) }));
    expect(r.status).toBe(413);
    expect(r.json).toEqual({ error: "too_large" });
    expect(sum(await doCalls())).toBe(before);
  });

  it("refuses a body over the cap sent without a length", async () => {
    const big = utf8(JSON.stringify({ ...okPut(), pad: "x".repeat(5000) }));
    const stream = new ReadableStream({
      start(c) {
        c.enqueue(big.slice(0, 3000));
        c.enqueue(big.slice(3000));
        c.close();
      },
    });
    const r = await raw("/v1/mbox/put", { method: "POST", headers: { "content-type": "application/json", "NW-Dev-IP": freshIp() }, body: stream });
    expect(r.status).toBe(413);
  });

  it("accepts the friends routes up to 8 KiB and not beyond", async () => {
    const a = await registered();
    const r = await call(a, "/v1/friends/list", JSON.stringify({}) + " ".repeat(8000));
    expect(r.status).toBe(200);
    const r2 = await call(a, "/v1/friends/list", JSON.stringify({}) + " ".repeat(8200));
    expect(r2.status).toBe(413);
  });

  it("refuses a wrong or missing content type", async () => {
    for (const ct of ["text/plain", "application/x-www-form-urlencoded", ""]) {
      const r = await raw("/v1/mbox/put", { method: "POST", headers: { "content-type": ct, "NW-Dev-IP": freshIp() }, body: JSON.stringify(okPut()) });
      expect(r.status).toBe(415);
    }
    const r = await raw("/v1/mbox/put", { method: "POST", headers: { "NW-Dev-IP": freshIp() }, body: JSON.stringify(okPut()) });
    expect(r.status).toBe(415);
  });

  it("refuses depth 5, unknown keys, missing keys and non-objects", async () => {
    const before = sum(await doCalls());
    const deep = { ...okPut(), x: { a: { b: { c: {} } } } };
    expect((await post("/v1/mbox/put", deep)).json.error).toBe("too_deep");
    expect((await post("/v1/mbox/put", { ...okPut(), extra: 1 })).json).toEqual({ error: "unknown_key" });
    const { blob: _b, ...missing } = okPut();
    expect((await post("/v1/mbox/put", missing)).json).toEqual({ error: "missing_key", field: "blob" });
    for (const body of ["[]", "null", "1", '"x"', "{", "{\"mbox\":NaN}", ""]) {
      expect((await post("/v1/mbox/put", body)).json.error).toBe("bad_json");
    }
    expect(sum(await doCalls())).toBe(before);
  });

  it("refuses wrong base64url lengths and forms", async () => {
    const id15 = b64uEncode(randomBytes(15));
    const id17 = b64uEncode(randomBytes(17));
    const good = b64uEncode(randomBytes(16));
    const padded = good + "==";
    const std = good.replace(/./, "+");
    const lastChar = good.slice(0, -1) + "B"; // non-zero trailing bits
    for (const m of [id15, id17, padded, std, lastChar, "", 16, null]) {
      const r = await post("/v1/mbox/put", { ...okPut(), mbox: m });
      expect(r.status).toBe(400);
      expect(r.json).toEqual({ error: "bad_field", field: "mbox" });
    }
    const huge = await post("/v1/mbox/put", { ...okPut(), blob: b64uEncode(randomBytes(2049)) });
    expect(huge.json).toEqual({ error: "bad_field", field: "blob" });
    const tiny = await post("/v1/mbox/put", { ...okPut(), blob: b64uEncode(randomBytes(27)) });
    expect(tiny.json).toEqual({ error: "bad_field", field: "blob" });
  });

  it("refuses huge integers and strings for numbers", async () => {
    const a = await registered();
    const base = { mbox: mbox(), owner_pub: b64uEncode(a.sign.pub), nonce: b64uEncode(randomBytes(16)), sig: b64uEncode(randomBytes(64)) };
    for (const ts of [1e300, -1, 1.5, "1700000000000", 2 ** 53, true]) {
      const r = await post("/v1/mbox/take", { ...base, ts });
      expect(r.json).toEqual({ error: "bad_field", field: "ts" });
    }
    const r = await post("/v1/mbox/take", '{"mbox":"x","ts":1e999}');
    expect(r.status).toBe(400);
  });

  it("never echoes input in an error", async () => {
    const marker = "ECHO_MARKER_123";
    const r = await post("/v1/mbox/put", { ...okPut(), [marker]: marker });
    expect(r.text.includes(marker)).toBe(false);
    const r2 = await post("/v1/mbox/put", { ...okPut(), to: marker });
    expect(r2.text.includes(marker)).toBe(false);
  });

  it("does not accept a WebSocket path without an upgrade", async () => {
    const r = await raw("/v1/ws/presence", { headers: { "NW-Dev-IP": freshIp() } });
    expect(r.status).toBe(426);
  });
});

describe("signed calls (PROTOCOL 1.10)", () => {
  it("refuses a signature by another key", async () => {
    const a = await registered();
    const b = await registered();
    // b signs, header claims a's key id and pub: verification fails
    const r = await call(a, "/v1/friends/list", {}, { mutate: () => randomBytes(64) });
    expect(r.status).toBe(401);
    const r2 = await call(a, "/v1/friends/list", {}, { signer: b, headers: { "NW-Pub": b64uEncode(a.sign.pub) } });
    expect(r2.status).toBe(401);
    expect(r2.json).toEqual({ error: "bad_sig" });
  });

  it("refuses a flipped bit in the signature, the body or the path", async () => {
    const a = await registered();
    const r = await call(a, "/v1/friends/list", {}, { mutate: (s) => ((s[10] ^= 1), s) });
    expect(r.json.error).toBe("bad_sig");
    // signature made for another body
    const h = await (await import("./helpers.js")).sigHeader(a, "POST", "/v1/friends/list", utf8("{}"));
    const r2 = await raw("/v1/friends/list", { method: "POST", headers: { "content-type": "application/json", "NW-Dev-IP": a.ip, ...h }, body: "{ }" });
    expect(r2.json.error).toBe("bad_sig");
    const h3 = await (await import("./helpers.js")).sigHeader(a, "POST", "/v1/friends/remove", utf8("{}"));
    const r3 = await raw("/v1/friends/list", { method: "POST", headers: { "content-type": "application/json", "NW-Dev-IP": a.ip, ...h3 }, body: "{}" });
    expect(r3.json.error).toBe("bad_sig");
  });

  it("accepts the high-S form of a signature; the nonce stops its replay", async () => {
    const a = await registered();
    const nonce = b64uEncode(randomBytes(16));
    const ts = Date.now();
    const r = await call(a, "/v1/friends/list", {}, { nonce, ts, mutate: (s) => C.highSVariant(s) });
    expect(r.status).toBe(200);
    const again = await call(a, "/v1/friends/list", {}, { nonce, ts });
    expect(again.status).toBe(409);
    expect(again.json).toEqual({ error: "replay" });
  });

  it("refuses timestamps outside +-120 s and tells the server time", async () => {
    const a = await registered();
    for (const off of [-121_000, 121_000, 10_000_000]) {
      const r = await call(a, "/v1/friends/list", {}, { ts: Date.now() + off });
      expect(r.status).toBe(401);
      expect(r.json.error).toBe("stale");
      expect(Math.abs(r.json.server_ms - Date.now())).toBeLessThan(5000);
    }
    expect((await call(a, "/v1/friends/list", {}, { ts: Date.now() - 100_000 })).status).toBe(200);
  });

  it("refuses a repeated nonce", async () => {
    const a = await registered();
    const nonce = b64uEncode(randomBytes(16));
    expect((await call(a, "/v1/friends/list", {}, { nonce })).status).toBe(200);
    expect((await call(a, "/v1/friends/list", {}, { nonce })).status).toBe(409);
  });

  it("refuses malformed NW-Sig and NW-Pub headers", async () => {
    const a = await registered();
    for (const headers of [
      { "NW-Sig": "" },
      { "NW-Sig": "2.a.b.c.d" },
      { "NW-Pub": b64uEncode(randomBytes(64)) },
      { "NW-Pub": "" },
    ]) {
      const r = await call(a, "/v1/friends/list", {}, { headers });
      expect(r.status).toBe(401);
    }
  });
});

describe("rate limit binding", () => {
  it("answers 429 from the Worker once an IP passes the anonymous limit, without DO calls", async () => {
    const ip = freshIp();
    let first429 = -1;
    for (let i = 0; i < 80; i++) {
      const r = await post("/v1/mbox/put", "{", ip); // junk: never reaches a DO either way
      if (r.status === 429) {
        first429 = i;
        break;
      }
    }
    expect(first429).toBeGreaterThan(0);
    const before = sum(await doCalls());
    const r = await post("/v1/mbox/put", okPut(), ip);
    expect(r.status).toBe(429);
    expect(r.json).toEqual({ error: "rate_limited" });
    expect(sum(await doCalls())).toBe(before);
  });
});
