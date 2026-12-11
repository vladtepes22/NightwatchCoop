import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { Relay, MAGIC, ERR } from "../relay.js";
import {
  b64u, unb64u, partyId, mintToken, importSigner, importVerifier, publicOf, verifyToken, tokenBody,
  ROLE_HOST, ROLE_GUEST, TOKEN_LEN,
} from "../token.js";

const vectors = JSON.parse(readFileSync(new URL("./vectors.json", import.meta.url), "utf8"));
const seed = unb64u(vectors.seed, 32);
const signer = await importSigner(seed);
const verifier = await importVerifier(await publicOf(seed));

let clock = 1_800_000_000_000;
const now = () => clock;
let peerSeq = 0x1000;
const mk = (limits = {}) => new Relay({ verifier, now, limits, randomU32: () => ++peerSeq });

const party = Uint8Array.from({ length: 16 }, (_, i) => i + 1);
const party2 = Uint8Array.from({ length: 16 }, (_, i) => 100 + i);
const tok = (role, p = party, exp = clock + 600_000) => mintToken(signer, role, p, exp);
const openFrame = (t) => Uint8Array.from([MAGIC, 0x4f, ...t]);
const data = (peer, payload) => {
  const b = new Uint8Array(6 + payload.length);
  b[0] = MAGIC;
  b[1] = 0x44;
  new DataView(b.buffer).setUint32(2, peer);
  b.set(payload, 6);
  return b;
};
const u32 = (b, o) => new DataView(b.buffer, b.byteOffset, b.length).getUint32(o);

async function hostAndGuest(r) {
  const [h] = await r.onDatagram(openFrame(await tok(ROLE_HOST)), "198.51.100.1", 9307);
  const [g] = await r.onDatagram(openFrame(await tok(ROLE_GUEST)), "203.0.113.5", 40000);
  return { h, g, peer: u32(g.buf, 2) };
}

test("vectors: party id and token are what the Worker must produce", async () => {
  const p = await partyId(unb64u(vectors.mbox, 16));
  assert.equal(b64u(p), vectors.party);
  const t = await mintToken(signer, vectors.role, p, vectors.exp);
  assert.equal(b64u(t), vectors.token);
  assert.equal(b64u(await publicOf(seed)), vectors.pub);
  assert.equal(t.length, TOKEN_LEN);
});

test("token checks: forged, expired, too far ahead, wrong length, wrong role", async () => {
  const t = await tok(ROLE_GUEST);
  assert.equal((await verifyToken(verifier, t, clock)).role, ROLE_GUEST);
  const forged = t.slice();
  forged[5] ^= 1;
  assert.equal((await verifyToken(verifier, forged, clock)).error, "bad_token");
  assert.equal((await verifyToken(verifier, await tok(ROLE_GUEST, party, clock - 1), clock)).error, "expired");
  assert.equal((await verifyToken(verifier, await tok(ROLE_GUEST, party, clock + 2 * 3600_000), clock)).error, "bad_token");
  assert.equal((await verifyToken(verifier, t.slice(0, 89), clock)).error, "bad_token");
  const otherKey = await importSigner(new Uint8Array(32).fill(7));
  assert.equal((await verifyToken(verifier, await mintToken(otherKey, ROLE_HOST, party, clock + 1000), clock)).error, "bad_token");
  const body = tokenBody(3, party, clock + 1000);
  assert.equal((await verifyToken(verifier, Uint8Array.from([...body, ...new Uint8Array(64)]), clock)).error, "bad_token");
});

test("a guest and its host: data both ways, the host learns the guest's peer id and address", async () => {
  const r = mk();
  const { h, g, peer } = await hostAndGuest(r);
  assert.equal(h.buf[1], 0x6f);
  assert.equal(u32(h.buf, 2), 0); // the host's peer id
  assert.equal(g.buf[6] & 1, 1); // a host is there
  const up = await r.onDatagram(data(0, Uint8Array.from([1, 2, 3])), "203.0.113.5", 40000);
  assert.equal(up.length, 1);
  assert.deepEqual([up[0].addr, up[0].port], ["198.51.100.1", 9307]);
  assert.equal(up[0].buf[1], 0x64);
  assert.equal(u32(up[0].buf, 2), peer);
  assert.deepEqual([...up[0].buf.subarray(6, 12)], [203, 0, 113, 5, 40000 >> 8, 40000 & 255]);
  assert.deepEqual([...up[0].buf.subarray(12)], [1, 2, 3]);
  const down = await r.onDatagram(data(peer, Uint8Array.from([9, 8])), "198.51.100.1", 9307);
  assert.deepEqual([down[0].addr, down[0].port], ["203.0.113.5", 40000]);
  assert.deepEqual([...down[0].buf], [MAGIC, 0x64, 0, 0, 0, 0, 9, 8]);
});

test("parties are separate: a guest of another party never reaches this host", async () => {
  const r = mk();
  await hostAndGuest(r);
  const [o] = await r.onDatagram(openFrame(await tok(ROLE_GUEST, party2)), "192.0.2.9", 5000);
  assert.equal(o.buf[6] & 1, 0); // no host in its party
  const out = await r.onDatagram(data(0, Uint8Array.from([1])), "192.0.2.9", 5000);
  assert.equal(out.length, 1);
  assert.deepEqual([...out[0].buf], [MAGIC, 0x78, ERR.no_host]);
  assert.equal(out[0].addr, "192.0.2.9");
});

test("no amplification: every answer to a source is at most the size of its datagram", async () => {
  const r = mk({ errRatePerAddr: 1000, errRateGlobal: 1000 });
  const frames = [
    openFrame(new Uint8Array(TOKEN_LEN)), // a bad token
    Uint8Array.from([MAGIC, 0x4b, 0, 0]), // keepalive without a session
    data(0, Uint8Array.from([1])), // data without a session
    Uint8Array.from([MAGIC, 0x4f]), // short open
    Uint8Array.from([0x00, 0x01, 0, 0]), // STUN-ish junk
  ];
  for (const f of frames) {
    const out = await r.onDatagram(f, "192.0.2.1", 1);
    for (const o of out) assert.ok(o.buf.length <= f.length, `answer ${o.buf.length} > request ${f.length}`);
  }
  const { peer } = await hostAndGuest(r);
  const k = await r.onDatagram(Uint8Array.from([MAGIC, 0x4b, 0, 0]), "203.0.113.5", 40000);
  assert.ok(k[0].buf.length <= 4);
  const unknown = await r.onDatagram(data(peer + 1, Uint8Array.from([1])), "198.51.100.1", 9307);
  assert.equal(unknown[0].buf[2], ERR.unknown_peer);
  assert.ok(unknown[0].buf.length <= 7);
});

test("refusals are rate-limited per address", async () => {
  const r = mk({ errRatePerAddr: 2 });
  let sent = 0;
  for (let i = 0; i < 50; i++) sent += (await r.onDatagram(Uint8Array.from([MAGIC, 0x4b, 0, 0]), "192.0.2.1", 1)).length;
  assert.equal(sent, 4); // the burst (twice the rate), then nothing
  assert.ok(r.stats().errSuppressed >= 46);
});

test("token checks are rate-limited per address before any signature work", async () => {
  const r = mk({ openRatePerAddr: 1, errRatePerAddr: 1000 });
  const t = await tok(ROLE_GUEST);
  const codes = [];
  for (let i = 0; i < 5; i++) codes.push((await r.onDatagram(openFrame(t), "192.0.2.7", 100 + i))[0].buf[1]);
  assert.deepEqual(codes, [0x6f, 0x6f, 0x78, 0x78, 0x78]);
});

test("caps: guests per party, sessions per address, sessions in all", async () => {
  const r = mk({ maxGuests: 2, maxPerAddr: 3, maxSessions: 5, openRatePerAddr: 100 });
  const t = await tok(ROLE_GUEST);
  const res = [];
  for (let i = 0; i < 3; i++) res.push((await r.onDatagram(openFrame(t), `192.0.2.${i}`, 1))[0].buf);
  assert.deepEqual(res.map((b) => b[1]), [0x6f, 0x6f, 0x78]);
  assert.equal(res[2][2], ERR.full);
  const t2 = await tok(ROLE_GUEST, party2);
  const same = [];
  for (let i = 0; i < 4; i++) same.push((await r.onDatagram(openFrame(t2), "192.0.2.50", 100 + i))[0].buf[1]);
  // 192.0.2.50: party2 holds 2 guests; the third and fourth are refused (party full), never a 4th session per address
  assert.deepEqual(same, [0x6f, 0x6f, 0x78, 0x78]);
  const p3 = Uint8Array.from({ length: 16 }, () => 33);
  const more = [];
  for (let i = 0; i < 3; i++) more.push((await r.onDatagram(openFrame(await tok(ROLE_HOST, p3)), `192.0.2.${60 + i}`, 1))[0].buf[1]);
  // 4 sessions so far, one more fits (5 in all)
  assert.deepEqual(more, [0x6f, 0x78, 0x78]);
  assert.equal(r.stats().sessions, 5);
});

test("per-session rate: a flood is cut, a normal stream passes", async () => {
  const r = mk({ frameRate: 10, byteRate: 1e9 });
  await hostAndGuest(r);
  let passed = 0;
  for (let i = 0; i < 100; i++) passed += (await r.onDatagram(data(0, Uint8Array.from([i])), "203.0.113.5", 40000)).length;
  assert.equal(passed, 20); // the burst
  clock += 1000;
  passed = 0;
  for (let i = 0; i < 5; i++) passed += (await r.onDatagram(data(0, Uint8Array.from([i])), "203.0.113.5", 40000)).length;
  assert.equal(passed, 5);
});

test("idle sessions expire; a keepalive keeps one; a re-open after expiry works", async () => {
  const r = mk();
  const { peer } = await hostAndGuest(r);
  clock += 40_000;
  await r.onDatagram(Uint8Array.from([MAGIC, 0x4b, 0, 0]), "198.51.100.1", 9307); // the host keeps alive, the guest not
  clock += 30_000;
  r.sweep();
  assert.equal(r.stats().hosts, 1);
  assert.equal(r.stats().guests, 0);
  const out = await r.onDatagram(data(peer, Uint8Array.from([1])), "198.51.100.1", 9307);
  assert.equal(out[0].buf[2], ERR.unknown_peer);
  const again = await r.onDatagram(openFrame(await tok(ROLE_GUEST)), "203.0.113.5", 40000);
  assert.equal(again[0].buf[1], 0x6f);
});

test("a new host session (a restart on another address) replaces the old one; guests follow it", async () => {
  const r = mk();
  const { peer } = await hostAndGuest(r);
  await r.onDatagram(openFrame(await tok(ROLE_HOST)), "198.51.100.2", 9307);
  assert.equal(r.stats().hosts, 1);
  const up = await r.onDatagram(data(0, Uint8Array.from([5])), "203.0.113.5", 40000);
  assert.equal(up[0].addr, "198.51.100.2");
  assert.equal(u32(up[0].buf, 2), peer);
  // the old host's frames are refused now
  const old = await r.onDatagram(data(peer, Uint8Array.from([5])), "198.51.100.1", 9307);
  assert.equal(old[0].buf[2], ERR.no_session);
});

test("a guest token cannot act as host, a refresh keeps the peer id", async () => {
  const r = mk();
  const { peer } = await hostAndGuest(r);
  const again = await r.onDatagram(openFrame(await tok(ROLE_GUEST)), "203.0.113.5", 40000);
  assert.equal(u32(again[0].buf, 2), peer);
  // a guest naming a peer reaches only its host, never another guest
  const [g2] = await r.onDatagram(openFrame(await tok(ROLE_GUEST)), "203.0.113.6", 40000);
  const out = await r.onDatagram(data(u32(g2.buf, 2), Uint8Array.from([1])), "203.0.113.5", 40000);
  assert.equal(out[0].addr, "198.51.100.1");
});
