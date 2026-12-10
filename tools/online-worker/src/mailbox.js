// Mailbox: one Durable Object per mailbox id, memory only (never storage). Blobs live 120 s, 32 at a time,
// 60 writes a minute. The host hello slot belongs to the first owner key while it lives; only the owner takes.

import { DurableObject } from "cloudflare:workers";
import { b64uEncode, b64uExact, randomBytes } from "./bytes.js";
import { keyId, verifySig, wsSigMessage } from "./nwcrypto.js";
import { T, opt, Invalid, parseChecked } from "./validate.js";
import { CLOSE, newAttachment, frameBytes, takeToken, send, closeWs, Window } from "./sockets.js";
import * as L from "./limits.js";

const b16 = T.bytes(16);
const blob = T.blob(L.BLOB_MIN, L.BLOB_MAX);
const type = T.text(/^[a-z_]{1,16}$/, 16);

const FRAMES = {
  auth: { type, key_id: b16, sig: T.bytes(64), sign_pub: T.bytes(65), tag: opt(b16) },
  hello: { type, blob },
  put: { type, to: T.target(), blob, slot: opt(b16) },
  take: { type },
};

const ok = (body = {}) => ({ status: 200, body });
const err = (status, code) => ({ status, body: { error: code } });

export class Mailbox extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.clock = 0;
    this.blobs = new Map(); // id -> { to, blob, exp, slot }
    this.slots = new Map(); // slot -> id
    this.helloSlot = null; // the host hello: { owner, blob, exp }
    this.writes = new Window();
    this.nonces = new Map();
    this.bySid = new Map();
    this.closed = new Set();
    this.bans = new Map(); // ip -> until (memory only)
    this.wsIp = new Map(); // sid -> ip
    this.pending = new Map(); // sid -> opened ms, sockets not yet authenticated
    let existing = 0;
    for (const ws of ctx.getWebSockets()) {
      const a = ws.deserializeAttachment();
      if (!a) continue;
      existing++;
      this.bySid.set(a.s, ws);
      if (!a.k) this.pending.set(a.s, a.o);
    }
    this.needResync = existing > 0;
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair('{"type":"ping"}', '{"type":"pong"}'));
  }

  now() {
    return Date.now() + this.clock;
  }

  wake() {
    if (!this.needResync) return;
    this.needResync = false;
    for (const ws of this.bySid.values()) {
      const a = ws.deserializeAttachment();
      if (a?.k) send(ws, { type: "resync" });
    }
  }

  purge(now) {
    for (const [id, b] of this.blobs) {
      if (b.exp > now) continue;
      this.blobs.delete(id);
      if (b.slot && this.slots.get(b.slot) === id) this.slots.delete(b.slot);
    }
    // The hello lives 120 s after its last post, or for as long as its owner holds a socket here.
    const h = this.helloSlot;
    if (h && h.exp <= now) {
      if (this.authed().some(({ a }) => a.ow && a.p === h.owner)) h.exp = now + L.MBOX_TTL_MS;
      else this.helloSlot = null;
    }
  }

  authed() {
    const out = [];
    for (const ws of this.bySid.values()) {
      const a = ws.deserializeAttachment();
      if (a?.k) out.push({ ws, a });
    }
    return out;
  }

  // The slot owner: the key of the live hello, else the key of an open owner socket.
  owner(now) {
    this.purge(now);
    if (this.helloSlot) return this.helloSlot.owner;
    for (const { a } of this.authed()) if (a.ow) return a.p;
    return null;
  }

  checkNonce(key, nonce, now) {
    if (this.nonces.size > 5000) for (const [k, exp] of this.nonces) if (exp < now) this.nonces.delete(k);
    const k = `${key}.${nonce}`;
    if ((this.nonces.get(k) ?? 0) > now) return false;
    this.nonces.set(k, now + L.NONCE_TTL_MS);
    return true;
  }

  write(now) {
    return this.writes.hit("w", now, 60_000, L.MBOX_WRITES_PER_MIN);
  }

  // ---------------- operations (HTTP and socket) ----------------

  doHello(ownerPub, blobB64, now) {
    const owner = this.owner(now);
    if (owner && owner !== ownerPub) return err(409, "slot_taken");
    if (!this.write(now)) return err(429, "mbox_rate");
    this.helloSlot = { owner: ownerPub, blob: blobB64, exp: now + L.MBOX_TTL_MS };
    for (const { ws, a } of this.authed()) {
      if (a.p === ownerPub && !a.ow) {
        a.ow = true;
        ws.serializeAttachment(a);
      }
      if (!a.ow) send(ws, { type: "hello", owner_pub: ownerPub, blob: blobB64 });
    }
    return ok();
  }

  doPut(to, blobB64, slot, now) {
    this.purge(now);
    if (!this.write(now)) return err(429, "mbox_rate");
    let id = slot ? this.slots.get(slot) : undefined;
    if (id && !this.blobs.has(id)) id = undefined;
    if (!id) {
      if (this.blobs.size >= L.MBOX_LIVE) return err(429, "mbox_full");
      id = b64uEncode(randomBytes(16));
      if (slot) this.slots.set(slot, id);
    }
    const entry = { to, blob: blobB64, exp: now + L.MBOX_TTL_MS, slot };
    this.blobs.set(id, entry);
    // Push: host blobs to the owner's sockets (delivered = taken), tagged blobs to sockets with that tag.
    const owner = this.owner(now);
    let delivered = false;
    for (const { ws, a } of this.authed()) {
      if (to === "host" ? a.ow && a.p === owner : a.tag === to) {
        if (send(ws, { type: "blob", id, to, blob: blobB64 })) delivered = true;
      }
    }
    if (to === "host" && delivered) {
      this.blobs.delete(id);
      if (slot) this.slots.delete(slot);
    }
    return ok({ id });
  }

  doTake(ownerPub, now) {
    if (this.owner(now) !== ownerPub) return err(403, "not_owner");
    const blobs = [];
    for (const [id, b] of this.blobs) {
      if (b.to !== "host") continue;
      blobs.push({ id, blob: b.blob });
      this.blobs.delete(id);
      if (b.slot) this.slots.delete(b.slot);
    }
    return ok({ blobs });
  }

  // ---------------- HTTP (RPC from the Worker, inputs already checked) ----------------

  put({ body }) {
    this.wake();
    return this.doPut(body.to, b64uEncode(body.blob), body.slot ? b64uEncode(body.slot) : undefined, this.now());
  }

  fetchTag({ body }) {
    this.wake();
    const now = this.now();
    this.purge(now);
    const tag = b64uEncode(body.tag);
    const blobs = [];
    for (const [id, b] of this.blobs) if (b.to === tag) blobs.push({ id, blob: b.blob });
    const hello = this.helloSlot ? { owner_pub: this.helloSlot.owner, blob: this.helloSlot.blob } : null;
    return ok({ hello, blobs });
  }

  hello({ body }) {
    this.wake();
    const now = this.now();
    const owner = b64uEncode(body.owner_pub);
    if (!this.checkNonce(owner, b64uEncode(body.nonce), now)) return err(409, "replay");
    return this.doHello(owner, b64uEncode(body.blob), now);
  }

  take({ body }) {
    this.wake();
    const now = this.now();
    const owner = b64uEncode(body.owner_pub);
    if (!this.checkNonce(owner, b64uEncode(body.nonce), now)) return err(409, "replay");
    return this.doTake(owner, now);
  }

  // ---------------- sockets ----------------

  async fetch(request) {
    this.wake();
    const now = this.now();
    this.sweep();
    const ip = request.headers.get("nw-ip") || "?";
    if ((this.bans.get(ip) ?? 0) > now) return new Response('{"error":"banned"}', { status: 429 });
    if (this.ctx.getWebSockets().length >= L.MBOX_SOCKETS) return new Response('{"error":"mbox_sockets"}', { status: 429 });
    const pair = new WebSocketPair();
    const server = pair[1];
    const a = newAttachment(now);
    this.ctx.acceptWebSocket(server);
    server.serializeAttachment(a);
    this.bySid.set(a.s, server);
    this.wsIp.set(a.s, ip);
    this.pending.set(a.s, now);
    send(server, { type: "challenge", nonce: a.n });
    return new Response(null, { status: 101, webSocket: pair[0] });
  }

  // Closes sockets that did not authenticate within 10 s. Runs on every event (no timers, so the object can
  // hibernate); a silent socket that never sends is closed at the next event or answered on its own next frame.
  sweep() {
    const now = this.now();
    for (const [sid, opened] of this.pending) {
      if (now - opened <= L.AUTH_DEADLINE_MS) continue;
      this.pending.delete(sid);
      const ws = this.bySid.get(sid);
      if (ws) this.drop(ws, ws.deserializeAttachment(), CLOSE.AUTH_TIMEOUT, "auth_timeout");
    }
  }

  drop(ws, a, code, reason) {
    closeWs(ws, code, reason);
    if (a) this.forget(a);
  }

  forget(a) {
    this.bySid.delete(a.s);
    this.wsIp.delete(a.s);
    this.pending.delete(a.s);
    this.closed.add(a.s);
    if (this.closed.size > 1000) this.closed.clear();
  }

  async webSocketMessage(ws, message) {
    this.wake();
    this.sweep();
    const a = ws.deserializeAttachment();
    if (!a || this.closed.has(a.s)) return;
    const now = this.now();
    const size = frameBytes(message);
    if (size < 0) return this.drop(ws, a, CLOSE.UNSUPPORTED, "binary");
    if (size > L.FRAME_CAP || !takeToken(a, now)) {
      this.bans.set(this.wsIp.get(a.s) ?? "?", now + L.BAN_MS);
      return this.drop(ws, a, CLOSE.POLICY, size > L.FRAME_CAP ? "too_big" : "rate");
    }
    ws.serializeAttachment(a);
    let t;
    try {
      t = JSON.parse(message).type;
    } catch {
      t = null;
    }
    if (!a.k) {
      if (t !== "auth" || now - a.o > L.AUTH_DEADLINE_MS) return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_required");
      return this.auth(ws, a, message, now);
    }
    if (typeof t !== "string" || !Object.hasOwn(FRAMES, t) || t === "auth") return send(ws, { type: "error", code: "unknown_type" });
    let f;
    try {
      f = parseChecked(message, FRAMES[t]);
    } catch (e) {
      return send(ws, { type: "error", code: e instanceof Invalid ? e.code : "bad_frame", ref: t });
    }
    let r;
    if (t === "hello") r = this.doHello(a.p, b64uEncode(f.blob), now);
    else if (t === "put") r = this.doPut(f.to, b64uEncode(f.blob), f.slot ? b64uEncode(f.slot) : undefined, now);
    else r = this.doTake(a.p, now);
    if (r.status !== 200) return send(ws, { type: "error", code: r.body.error, ref: t });
    send(ws, { type: `${t}_ok`, ...r.body });
  }

  async auth(ws, a, message, now) {
    let f;
    try {
      f = parseChecked(message, FRAMES.auth);
    } catch {
      return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_failed");
    }
    const kid = await keyId(f.sign_pub);
    const nonce = b64uExact(a.n, 32);
    if (b64uEncode(kid) !== b64uEncode(f.key_id) || !(await verifySig(f.sign_pub, f.sig, wsSigMessage(nonce, f.key_id)))) {
      return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_failed");
    }
    a.k = b64uEncode(f.key_id);
    this.pending.delete(a.s);
    a.p = b64uEncode(f.sign_pub);
    a.n = null;
    a.tag = f.tag ? b64uEncode(f.tag) : null;
    a.ow = this.owner(now) === a.p;
    ws.serializeAttachment(a);
    send(ws, { type: "ready", owner: a.ow, server_ms: now });
    if (this.helloSlot && !a.ow) send(ws, { type: "hello", owner_pub: this.helloSlot.owner, blob: this.helloSlot.blob });
    // Waiting blobs: host blobs go to the owner (and count as taken), tagged ones to their tag.
    for (const [id, b] of this.blobs) {
      if (b.to === "host" ? a.ow : b.to === a.tag) {
        send(ws, { type: "blob", id, to: b.to, blob: b.blob });
        if (b.to === "host") {
          this.blobs.delete(id);
          if (b.slot) this.slots.delete(b.slot);
        }
      }
    }
  }

  async webSocketClose(ws, code) {
    const a = ws.deserializeAttachment();
    if (a) this.forget(a);
    closeWs(ws, code === 1005 || code === 1006 ? 1000 : code, "");
  }

  async webSocketError(ws) {
    const a = ws.deserializeAttachment();
    if (a) this.forget(a);
  }

  testHook(op, arg) {
    if (this.env.NW_TEST !== "1") throw new Error("test hooks off");
    if (op === "clock") this.clock = arg;
    else if (op === "sweep") this.sweep();
    else if (op === "state") return { blobs: this.blobs.size, hello: !!this.helloSlot, sockets: this.ctx.getWebSockets().length };
    return null;
  }
}
