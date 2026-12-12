// Test client: identities, signed calls and sockets against the Worker in the Workers vitest pool.

import { exports, env } from "cloudflare:workers";
import { b64uEncode, b64uExact, utf8, randomBytes, concat } from "../src/bytes.js";
import * as C from "../src/nwcrypto.js";

export const BASE = "https://api.test";
let ipSeq = 0;
// Synthetic client addresses (any short string is accepted with NW_DEV=1).
export const freshIp = () => `test-client-${++ipSeq}-${Math.random().toString(36).slice(2, 8)}`;

export const hub = () => env.HUB.get(env.HUB.idFromName("hub"));

// The Hub's rate windows live in its memory (PROTOCOL.md 4, "Soft and hard limits") and start again when it
// hibernates: after 10 s without an event, and in the tests' workerd under machine load also mid-test (seen after
// 150 ms). A test that counts against them runs in one object life: an open call (test hook "pin") keeps the Hub
// in memory, and the test fails if it restarted all the same.
export async function oneHubLife(fn) {
  const h = hub();
  const pin = h.testHook("pin");
  if (!(await h.testHook("pinned"))) throw new Error("the Hub is not pinned");
  try {
    const out = await fn();
    if (!(await h.testHook("pinned"))) throw new Error("the Hub restarted during the test");
    return out;
  } finally {
    await h.testHook("unpin");
    await pin.catch(() => {});
  }
}
export const mboxStub = (mbox) => env.MAILBOX.get(env.MAILBOX.idFromName(b64uEncode(mbox)));

export async function newIdentity(ip = freshIp()) {
  const sign = await C.generateSignPair();
  const dh = await C.generateDhPair();
  const keyId = await C.keyId(sign.pub);
  const dhSig = await C.sign(sign.priv, C.dhSigMessage(dh.pub));
  return { sign, dh, keyId, key: b64uEncode(keyId), dhSig, ip };
}

export async function sigHeader(ident, method, path, body, opts = {}) {
  const ts = String(opts.ts ?? Date.now());
  const nonce = opts.nonce ?? b64uEncode(randomBytes(16));
  const msg = await C.httpSigMessage(method, path, ts, nonce, body, ident.key);
  let sig = await C.sign(ident.sign.priv, msg);
  if (opts.mutate) sig = opts.mutate(sig);
  return { "NW-Sig": `1.${ident.key}.${ts}.${nonce}.${b64uEncode(sig)}`, "NW-Pub": b64uEncode(ident.sign.pub) };
}

export async function raw(path, init = {}) {
  const res = await exports.default.fetch(BASE + path, init);
  const text = await res.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {
    // not JSON
  }
  return { status: res.status, json, text, headers: res.headers };
}

// Signed POST. opts: ts, nonce, mutate(sig), headers, signer (another identity signs).
export async function call(ident, path, body = {}, opts = {}) {
  const bytes = typeof body === "string" ? utf8(body) : utf8(JSON.stringify(body));
  const h = await sigHeader(opts.signer ?? ident, "POST", path, bytes, opts);
  return raw(path, {
    method: "POST",
    headers: { "content-type": "application/json", "NW-Dev-IP": ident.ip, ...h, ...(opts.headers ?? {}) },
    body: bytes,
  });
}

export async function post(path, body, ip = freshIp(), headers = {}) {
  return raw(path, {
    method: "POST",
    headers: { "content-type": "application/json", "NW-Dev-IP": ip, ...headers },
    body: typeof body === "string" ? body : JSON.stringify(body),
  });
}

export const regBody = (ident, pow) => ({
  dh_pub: b64uEncode(ident.dh.pub),
  dh_sig: b64uEncode(ident.dhSig),
  ...(pow ? { pow: { day: pow.day, n: b64uEncode(pow.n) } } : {}),
});

// The work a refusal asks for (PROTOCOL 1.13): { day, n }.
export async function solve(ident, asked) {
  return { day: asked.day, n: await C.workSolve(ident.keyId, asked.day, asked.bits) };
}

// One register call the way a launcher makes it: without work first, then with the work the refusal names.
export async function registerCall(ident, opts) {
  let r = await call(ident, "/v1/id/register", regBody(ident), opts);
  for (let i = 0; i < 3 && r.status === 428 && r.json?.error === "pow_required"; i++) {
    r = await call(ident, "/v1/id/register", regBody(ident, await solve(ident, r.json.pow)), opts);
  }
  return r;
}

export async function register(ident) {
  const r = await registerCall(ident);
  if (r.status !== 201 && r.status !== 200) throw new Error(`register ${r.status} ${r.text}`);
  ident.code = r.json.code;
  return ident;
}

export async function registered(ip) {
  return register(await newIdentity(ip));
}

export const note = () => b64uEncode(randomBytes(60));
export const blob = (n = 64) => b64uEncode(randomBytes(n));

export async function makeFriends(a, b) {
  const r1 = await call(a, "/v1/friends/request", { to: b.key, note: note() });
  if (r1.status !== 200) throw new Error(`request ${r1.status} ${r1.text}`);
  const r2 = await call(b, "/v1/friends/accept", { from: a.key, note: note() });
  if (r2.status !== 200) throw new Error(`accept ${r2.status} ${r2.text}`);
}

export class Sock {
  static async open(path, ip = freshIp(), headers = {}) {
    const res = await exports.default.fetch(BASE + path, { headers: { Upgrade: "websocket", "NW-Dev-IP": ip, ...headers } });
    if (res.status !== 101) return { status: res.status, json: await res.json().catch(() => null) };
    const s = new Sock(res.webSocket);
    s.status = 101;
    return s;
  }

  constructor(ws) {
    this.ws = ws;
    this.queue = [];
    this.waiters = [];
    this.closed = null;
    ws.accept();
    ws.addEventListener("message", (e) => {
      this.queue.push(JSON.parse(e.data));
      this.wake();
    });
    ws.addEventListener("close", (e) => {
      this.closed = { code: e.code, reason: e.reason };
      this.wake();
    });
  }

  wake() {
    const w = this.waiters;
    this.waiters = [];
    for (const f of w) f();
  }

  sendRaw(text) {
    this.ws.send(text);
  }

  send(obj) {
    this.ws.send(JSON.stringify(obj));
  }

  // Next frame of this type (earlier frames of other types stay queued).
  async next(type, ms = 3000) {
    const end = Date.now() + ms;
    for (;;) {
      const i = this.queue.findIndex((m) => m.type === type);
      if (i >= 0) return this.queue.splice(i, 1)[0];
      if (this.closed) throw new Error(`closed ${this.closed.code} ${this.closed.reason} waiting for ${type}`);
      await this.wait(end);
      if (Date.now() >= end) {
        const j = this.queue.findIndex((m) => m.type === type);
        if (j >= 0) return this.queue.splice(j, 1)[0];
        throw new Error(`timeout waiting for ${type}; queued: ${this.queue.map((m) => m.type).join(",")}`);
      }
    }
  }

  async waitClose(ms = 3000) {
    const end = Date.now() + ms;
    while (!this.closed && Date.now() < end) await this.wait(end);
    return this.closed;
  }

  // Resolves on the next event or after a short real delay.
  wait(end) {
    return new Promise((resolve) => {
      const t = setTimeout(resolve, Math.max(1, Math.min(50, end - Date.now())));
      this.waiters.push(() => {
        clearTimeout(t);
        resolve();
      });
    });
  }

  // Nothing of this type arrives within ms.
  async none(type, ms = 300) {
    try {
      await this.next(type, ms);
      return false;
    } catch {
      return true;
    }
  }

  close() {
    try {
      this.ws.close(1000, "");
    } catch {
      // closed
    }
  }
}

export async function presence(ident) {
  const s = await Sock.open("/v1/ws/presence", ident.ip);
  if (s.status !== 101) throw new Error(`presence ${s.status}`);
  const ch = await s.next("challenge");
  const nonce = b64uExact(ch.nonce, 32);
  const sig = await C.sign(ident.sign.priv, C.wsSigMessage(nonce, ident.keyId));
  s.send({ type: "auth", key_id: ident.key, sig: b64uEncode(sig) });
  s.ready = await s.next("ready");
  return s;
}

export async function mboxSocket(ident, mbox, tag) {
  const s = await Sock.open("/v1/ws/mbox", ident.ip, { "NW-Mbox": b64uEncode(mbox) });
  if (s.status !== 101) return s;
  const ch = await s.next("challenge");
  const sig = await C.sign(ident.sign.priv, C.wsSigMessage(b64uExact(ch.nonce, 32), ident.keyId));
  s.send({
    type: "auth",
    key_id: ident.key,
    sig: b64uEncode(sig),
    sign_pub: b64uEncode(ident.sign.pub),
    ...(tag ? { tag: b64uEncode(tag) } : {}),
  });
  s.ready = await s.next("ready");
  return s;
}

// Status frame for a set of friends: random body, one 60-byte wrap per friend.
export function statusFrame(friends, extra = {}) {
  const wraps = concat(...friends.map((f) => concat(f.keyId, randomBytes(60))));
  return { type: "status", body: blob(80), wraps: b64uEncode(wraps), ...extra };
}

export async function ownerBody(ident, mbox, extra = {}, opts = {}) {
  const ts = opts.ts ?? Date.now();
  const nonce = opts.nonce ?? randomBytes(16);
  const sig = await C.sign(ident.sign.priv, C.mboxOwnMessage(mbox, ts, nonce));
  return {
    mbox: b64uEncode(mbox),
    owner_pub: b64uEncode(ident.sign.pub),
    ts,
    nonce: b64uEncode(nonce),
    sig: b64uEncode(opts.mutate ? opts.mutate(sig) : sig),
    ...extra,
  };
}

export async function lobbyRow(ident, extra = {}) {
  const rowId = randomBytes(16);
  const sess = await C.generateDhPair();
  const sessSig = await C.sign(ident.sign.priv, C.lobbySessMessage(rowId, sess.pub));
  return {
    row_id: b64uEncode(rowId),
    route: "internet",
    pw: false,
    players: 1,
    max: 4,
    build: "nightwatch-coop-test-0000",
    mods: "Vanilla",
    rand: false,
    rules: [1, 2],
    area: 10,
    phase: 0,
    ng: 0,
    sess_pub: b64uEncode(sess.pub),
    sess_sig: b64uEncode(sessSig),
    ...extra,
  };
}

export { b64uEncode, b64uExact, randomBytes, utf8, C };
