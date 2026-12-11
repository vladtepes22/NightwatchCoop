import { describe, it, expect } from "vitest";
import { newIdentity, post, ownerBody, blob, b64uEncode, randomBytes } from "./helpers.js";
import { relayConfig, relayAnswer } from "../src/relay.js";
import vectors from "../../relay-server/test/vectors.json";
import { unb64u, importVerifier, verifyToken, partyId, ROLE_HOST, ROLE_GUEST } from "../../relay-server/token.js";

const verifier = await importVerifier(unb64u(vectors.pub, 32));
const token = (r) => unb64u(r.json.relay.token, 90);

describe("relay tokens (PROTOCOL 11)", () => {
  it("off until both RELAY_ADDRS and RELAY_KEY are set and well-formed", async () => {
    expect(await relayConfig({})).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "", RELAY_KEY: vectors.seed })).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "relay.example:9410" })).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "relay.example:9410", RELAY_KEY: "short" })).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "relay.example:70000", RELAY_KEY: vectors.seed })).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "http://x:1", RELAY_KEY: vectors.seed })).toBe(null);
    expect(await relayConfig({ RELAY_ADDRS: "a:1,b:2,c:3,d:4,e:5", RELAY_KEY: vectors.seed })).toBe(null);
    const cfg = await relayConfig({ RELAY_ADDRS: " relay.example:9410 , 192.0.2.4:9410", RELAY_KEY: vectors.seed });
    expect(cfg.addrs).toEqual(["relay.example:9410", "192.0.2.4:9410"]);
  });

  it("the Worker's token is byte for byte the shared vector (same key, party, role and expiry)", async () => {
    const cfg = await relayConfig({ RELAY_ADDRS: "r:1", RELAY_KEY: vectors.seed });
    const a = await relayAnswer(cfg, false, unb64u(vectors.mbox, 16), vectors.exp - 20 * 60 * 1000);
    expect(a.relay.exp).toBe(vectors.exp);
    expect(a.relay.token).toBe(vectors.token);
  });

  it("a guest gets a guest token for the party id of its mailbox, without any signature", async () => {
    const mbox = randomBytes(16);
    const r = await post("/v1/relay/guest", { mbox: b64uEncode(mbox) });
    expect(r.status).toBe(200);
    expect(r.json.relay.addrs).toEqual(["relay.test.invalid:9410"]);
    const t = await verifyToken(verifier, token(r), Date.now());
    expect(t.role).toBe(ROLE_GUEST);
    expect(b64uEncode(t.party)).toBe(b64uEncode(await partyId(mbox)));
    expect(t.party).not.toEqual(mbox.slice(0, 16));
    expect(r.json.relay.exp).toBeGreaterThan(Date.now() + 19 * 60 * 1000);
  });

  it("a host token only for the mailbox's owner: not for another key, a replayed or a stale signature", async () => {
    const host = await newIdentity();
    const thief = await newIdentity();
    const mbox = randomBytes(16);
    // nobody owns the slot yet: no host token
    expect((await post("/v1/relay/host", await ownerBody(host, mbox))).json.error).toBe("not_owner");
    expect((await post("/v1/mbox/hello", await ownerBody(host, mbox, { blob: blob() }))).status).toBe(200);
    const ok = await post("/v1/relay/host", await ownerBody(host, mbox));
    expect(ok.status).toBe(200);
    expect((await verifyToken(verifier, token(ok), Date.now())).role).toBe(ROLE_HOST);
    const t = await post("/v1/relay/host", await ownerBody(thief, mbox));
    expect(t.status).toBe(403);
    expect(t.json.error).toBe("not_owner");
    const nonce = randomBytes(16);
    expect((await post("/v1/relay/host", await ownerBody(host, mbox, {}, { nonce }))).status).toBe(200);
    expect((await post("/v1/relay/host", await ownerBody(host, mbox, {}, { nonce }))).json.error).toBe("replay");
    expect((await post("/v1/relay/host", await ownerBody(host, mbox, {}, { ts: Date.now() - 600_000 }))).json.error).toBe("stale");
    const bad = await post("/v1/relay/host", await ownerBody(host, mbox, {}, { mutate: (s) => s.map((b, i) => (i === 3 ? b ^ 1 : b)) }));
    expect(bad.json.error).toBe("bad_sig");
  });

  it("fixed key sets: an unknown key or a missing mbox is refused", async () => {
    expect((await post("/v1/relay/guest", { mbox: b64uEncode(randomBytes(16)), role: "host" })).json.error).toBe("unknown_key");
    expect((await post("/v1/relay/guest", {})).json.error).toBe("missing_key");
    expect((await post("/v1/relay/guest", { mbox: "short" })).json.error).toBe("bad_field");
  });
});
