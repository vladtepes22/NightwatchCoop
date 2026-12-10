import { describe, it, expect } from "vitest";
import { newIdentity, register, registered, call, raw, b64uEncode, C, freshIp, hub } from "./helpers.js";

describe("info and routing", () => {
  it("answers info with the versions and the server time", async () => {
    const r = await raw("/v1/info");
    expect(r.status).toBe(200);
    expect(r.json.versions).toEqual([1]);
    expect(Math.abs(r.json.server_ms - Date.now())).toBeLessThan(5000);
  });

  it("answers 404 for unknown routes, other methods and query strings, without a DO call", async () => {
    const before = await hub().devCounters();
    for (const [path, init] of [
      ["/v1/nope", {}],
      ["/v2/info", {}],
      ["/v1/id/register", { method: "GET" }],
      ["/v1/info?x=1", {}],
      ["/", {}],
    ]) {
      const r = await raw(path, init);
      expect(r.status).toBe(404);
      expect(r.json).toEqual({ error: "not_found" });
    }
    const after = await hub().devCounters();
    expect(after.rpc).toBe(before.rpc + 0); // devCounters itself is not counted
  });
});

describe("register and lookup", () => {
  it("registers a key, returns its friend code, and is idempotent for the same keys", async () => {
    const a = await newIdentity();
    const r = await call(a, "/v1/id/register", { dh_pub: b64uEncode(a.dh.pub), dh_sig: b64uEncode(a.dhSig) });
    expect(r.status).toBe(201);
    expect(r.json.code).toBe(await C.friendCode(a.sign.pub));
    expect(r.json.key_id).toBe(a.key);
    const again = await call(a, "/v1/id/register", { dh_pub: b64uEncode(a.dh.pub), dh_sig: b64uEncode(a.dhSig) });
    expect(again.status).toBe(200);
    expect(again.json.existing).toBe(true);
  });

  it("refuses the same signing key with another ECDH key", async () => {
    const a = await registered();
    const dh2 = await C.generateDhPair();
    const sig2 = await C.sign(a.sign.priv, C.dhSigMessage(dh2.pub));
    const r = await call(a, "/v1/id/register", { dh_pub: b64uEncode(dh2.pub), dh_sig: b64uEncode(sig2) });
    expect(r.status).toBe(409);
    expect(r.json.error).toBe("exists");
  });

  it("refuses a dh_sig that does not verify", async () => {
    const a = await newIdentity();
    const other = await newIdentity();
    const r = await call(a, "/v1/id/register", { dh_pub: b64uEncode(a.dh.pub), dh_sig: b64uEncode(other.dhSig) });
    expect(r.status).toBe(400);
    expect(r.json.error).toBe("bad_dh_sig");
  });

  it("allows 5 new identities per IP and day", async () => {
    const ip = freshIp();
    for (let i = 0; i < 5; i++) await register(await newIdentity(ip));
    const sixth = await newIdentity(ip);
    const r = await call(sixth, "/v1/id/register", { dh_pub: b64uEncode(sixth.dh.pub), dh_sig: b64uEncode(sixth.dhSig) });
    expect(r.status).toBe(429);
    expect(r.json.error).toBe("register_limit");
  });

  it("looks up a friend code in any accepted spelling", async () => {
    const a = await registered();
    const b = await registered();
    const sloppy = a.code.toLowerCase().replace(/-/g, " ");
    const r = await call(b, "/v1/id/lookup", { code: sloppy });
    expect(r.status).toBe(200);
    expect(r.json).toEqual({ key_id: a.key, sign_pub: b64uEncode(a.sign.pub), dh_pub: b64uEncode(a.dh.pub), dh_sig: b64uEncode(a.dhSig) });
    // The receiver can check the answer against the code (self-certifying).
    expect(await C.friendCode(a.sign.pub)).toBe(a.code);
  });

  it("answers unknown and malformed codes", async () => {
    const b = await registered();
    expect((await call(b, "/v1/id/lookup", { code: "NWF-0000-0000-0000-0000" })).json.error).toBe("unknown_code");
    expect((await call(b, "/v1/id/lookup", { code: "NWF-0000-0000-0000-000I" })).json.error).toBe("bad_code");
    expect((await call(b, "/v1/id/lookup", { code: "XYZ-0000-0000-0000-0000" })).json.error).toBe("bad_code");
  });

  it("refuses calls from unregistered keys", async () => {
    const a = await newIdentity();
    const r = await call(a, "/v1/friends/list", {});
    expect(r.status).toBe(403);
    expect(r.json.error).toBe("not_registered");
  });
});
