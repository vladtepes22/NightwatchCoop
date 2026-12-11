// Mailbox: one Durable Object per mailbox id. Blobs, hellos and sockets live in memory only; the one thing written to
// storage is the slot reservation below (a hash, never a key). Blobs live 120 s. The host hello slot belongs to the
// first owner key while it lives; only the owner takes (PROTOCOL 2.3, 3.3, 4).
//
// Budgets (review S3): the owner's hellos and socket puts have their own budget and never queue behind guests. Guest
// writes are counted per source (an address, a /56 for IPv6): 20 a minute each, 60 a minute in all, and past those 60 a
// source with fewer than 4 writes this minute still gets in (up to 120 a minute), so a few flooding sources cannot
// starve a new guest. Live blobs: 8 per source, 64 for guests, 32 for the owner. Sockets: 4 per source, 16 places for
// non-owners plus 2 kept free at the door, so the owner's socket still gets in when strangers hold the 16.
//
// Grace period: when the hello lapses (no refresh for 120 s and no owner socket), the slot stays reserved for the same
// key for 10 minutes: long enough for a launcher or game restart, a crash relaunch, a short sleep or a deploy's
// reconnect wave (backoff at most ~90 s), short enough that a party code reused by another identity is free again soon.
// The reservation is kept in storage as {h: SHA-256("nw-resv-v1" || mbox || owner key)[0..16], until}, so it survives
// a deploy or an eviction (memory is lost then); it is written when a new owner takes the slot and again at most every
// 5 minutes while the owner is live, and an alarm deletes it when it ends. The hash cannot be tied to an identity
// without the mailbox id, which only a holder of the party code can compute.

import { DurableObject } from "cloudflare:workers";
import { b64uEncode, b64uExact, randomBytes, utf8, concat } from "./bytes.js";
import { keyId, verifySig, wsSigMessage } from "./nwcrypto.js";
import { T, opt, Invalid, parseChecked } from "./validate.js";
import { CLOSE, newAttachment, frameBytes, takeToken, send, closeWs, Window } from "./sockets.js";
import * as L from "./limits.js";

const b16 = T.bytes(16);
const blob = T.blob(L.BLOB_MIN, L.BLOB_MAX);
const type = T.text(/^[a-z_]{1,16}$/, 16);
const MIN = 60_000;
const OWNER = "owner"; // the source of blobs the owner's socket posted

const FRAMES = {
  auth: { type, key_id: b16, sig: T.bytes(64), sign_pub: T.bytes(65), tag: opt(b16) },
  hello: { type, blob },
  put: { type, to: T.target(), blob, slot: opt(b16) },
  take: { type },
};

const ok = (body = {}) => ({ status: 200, body });
const err = (status, code) => ({ status, body: { error: code } });

export async function resvHash(mboxB64, ownerB64) {
  const mbox = b64uExact(mboxB64, 16);
  const pub = b64uExact(ownerB64, 65);
  if (!mbox || !pub) return null;
  const d = await crypto.subtle.digest("SHA-256", concat(utf8("nw-resv-v1"), mbox, pub));
  return b64uEncode(new Uint8Array(d, 0, 16));
}

export class Mailbox extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.clock = 0;
    this.blobs = new Map(); // id -> { to, blob, exp, slot, src }
    this.slots = new Map(); // slot -> id
    this.helloSlot = null; // the host hello: { owner, blob, exp }
    this.resv = null; // { owner?, h, until, stored }: the slot's reservation (owner known only in memory)
    this.mbox = null; // b64u mailbox id, from the first call that names it
    this.writes = new Window();
    this.nonces = new Map(); // "key.nonce" -> expiry: the owner's calls and a new owner's claim only (begin)
    this.nonceCap = L.MBOX_NONCE_CAP;
    this.nonceFullSweep = 0;
    this.hold = 0; // test hook: ms to wait after each await of a socket frame (NW_TEST only)
    this.bySid = new Map();
    this.closed = new Set();
    this.bans = new Map(); // source id -> until (memory only)
    this.srcIds = new Map(); // source key -> short random id kept in socket attachments (memory only)
    this.pending = new Map(); // sid -> opened ms, sockets not yet authenticated
    let existing = 0;
    for (const ws of ctx.getWebSockets()) {
      const a = ws.deserializeAttachment();
      if (!a) continue;
      existing++;
      this.bySid.set(a.s, ws);
      if (a.m) this.mbox = a.m;
      if (!a.k) this.pending.set(a.s, a.o);
    }
    this.needResync = existing > 0;
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair('{"type":"ping"}', '{"type":"pong"}'));
    ctx.blockConcurrencyWhile(async () => {
      const r = await ctx.storage.get("resv");
      if (r && typeof r.h === "string" && Number.isSafeInteger(r.until)) this.resv = { h: r.h, until: r.until, stored: r.until };
    });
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

  srcId(src) {
    let id = this.srcIds.get(src);
    if (!id) {
      if (this.srcIds.size > 10_000) this.srcIds.clear();
      id = b64uEncode(randomBytes(6));
      this.srcIds.set(src, id);
    }
    return id;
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
      if (this.authed().some(({ a }) => a.ow && a.p === h.owner)) {
        h.exp = now + L.MBOX_TTL_MS;
        this.reserve(h.owner, this.resv?.h, now);
      } else this.helloSlot = null;
    }
    if (this.writes.map.size > 5000) this.writes.purge(now, MIN);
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

  // The live reservation, or null (an ended one is dropped, from storage too).
  reservation(now) {
    const r = this.resv;
    if (!r) return null;
    if (r.until > now) return r;
    this.resv = null;
    this.ctx.storage.deleteAll().catch(() => {});
    this.ctx.storage.deleteAlarm().catch(() => {});
    return null;
  }

  // Does the reservation (if any) let this key take the slot? h = resvHash of the key, computed by the caller.
  reservedFor(ownerPub, h, now) {
    const r = this.reservation(now);
    if (!r) return true;
    return r.owner ? r.owner === ownerPub : h !== null && r.h === h;
  }

  // The owner is live (a hello post, or its socket keeps the hello alive): hold the slot for it 120 s + 10 min from now.
  reserve(ownerPub, h, now) {
    let r = this.resv;
    if (!r || (r.owner ? r.owner !== ownerPub : r.h !== h)) {
      if (!h) return; // no mailbox id known yet: nothing to hash (cannot happen through the Worker)
      r = this.resv = { owner: ownerPub, h, until: 0, stored: 0 };
    }
    r.owner = ownerPub;
    r.until = now + L.MBOX_TTL_MS + L.MBOX_GRACE_MS;
    if (r.until - r.stored < L.MBOX_RESV_REFRESH_MS) return;
    r.stored = r.until;
    this.ctx.storage.put("resv", { h: r.h, until: r.until }).catch(() => {});
    // Real time for the alarm (the test clock only shifts this object's view).
    this.ctx.storage.setAlarm(r.until - this.clock).catch(() => {});
  }

  async alarm() {
    const r = await this.ctx.storage.get("resv");
    if (r && r.until > this.now()) {
      await this.ctx.storage.setAlarm(r.until - this.clock);
      return;
    }
    const live = this.resv;
    if (live && live.until > this.now()) {
      // refreshed in memory since the last write: write that and wait for it
      live.stored = live.until;
      await this.ctx.storage.put("resv", { h: live.h, until: live.until });
      await this.ctx.storage.setAlarm(live.until - this.clock);
      return;
    }
    this.resv = null;
    await this.ctx.storage.deleteAll();
  }

  // Replay memory, as the Hub's: entries go in with a constant TTL (a re-set one is deleted first), so the Map's order
  // is expiry order and the sweep stops at the first live entry; a full pass at the cap (at most once a second) covers
  // a clock that stepped back. A nonce is recorded only once the call is allowed (replay, then owner or a free slot,
  // then the cap), so a flood from keys that do not own the slot leaves nothing; at the cap a call is refused
  // (retryable 429) rather than a live nonce forgotten.
  sweepNonces(now) {
    for (const [k, exp] of this.nonces) {
      if (exp > now) break;
      this.nonces.delete(k);
    }
    if (this.nonces.size >= this.nonceCap && (now - this.nonceFullSweep >= 1000 || now < this.nonceFullSweep)) {
      this.nonceFullSweep = now;
      for (const [k, exp] of this.nonces) if (exp <= now) this.nonces.delete(k);
    }
  }

  // 409 `replay` if this nonce is live (nothing recorded).
  seenNonce(nk, now) {
    this.sweepNonces(now);
    return (this.nonces.get(nk) ?? 0) > now ? err(409, "replay") : null;
  }

  nonceFull() {
    return this.nonces.size >= this.nonceCap ? err(429, "rate_limited") : null;
  }

  recordNonce(nk, now) {
    this.nonces.delete(nk);
    this.nonces.set(nk, now + L.NONCE_TTL_MS);
  }

  // The socket is still open and known: checked after every await that precedes a state change tied to it.
  live(a) {
    return !!a && !this.closed.has(a.s) && this.bySid.has(a.s);
  }

  async held() {
    if (this.hold) await new Promise((r) => setTimeout(r, this.hold));
  }

  // A guest-side write (put, or a hello that would take a free slot) from one source.
  admitWrite(src, now) {
    const mine = this.writes.count(`s:${src}`, now, MIN);
    if (mine >= L.MBOX_WRITES_PER_SRC_MIN) return false;
    const all = this.writes.count("all", now, MIN);
    if (all >= L.MBOX_WRITES_PER_MIN && (mine >= L.MBOX_WRITES_FLOOR || all >= L.MBOX_WRITES_HARD)) return false;
    this.writes.add(`s:${src}`, now);
    this.writes.add("all", now);
    return true;
  }

  liveCount(pred) {
    let n = 0;
    for (const b of this.blobs.values()) if (pred(b)) n++;
    return n;
  }

  // ---------------- operations (HTTP and socket) ----------------

  // h: resvHash(mbox, ownerPub), computed before (no await in here, so nothing changes in between). nk: the signed
  // HTTP call's "key.nonce" (replay already checked), recorded only once the hello is allowed; null on a socket.
  doHello(ownerPub, blobB64, now, src, h, nk = null) {
    const owner = this.owner(now);
    if (owner && owner !== ownerPub) return err(409, "slot_taken");
    if (!owner && !this.reservedFor(ownerPub, h, now)) return err(409, "slot_taken");
    const full = nk !== null && this.nonceFull();
    if (full) return full;
    // The owner (the live one, or the reservation's) refreshes on its own budget; a new claim counts as a guest write.
    const mine = owner === ownerPub || this.resv?.owner === ownerPub || (h !== null && this.resv?.h === h);
    if (mine ? !this.writes.hit("hello", now, MIN, L.MBOX_OWNER_HELLOS_PER_MIN) : !this.admitWrite(src, now)) {
      return err(429, "mbox_rate");
    }
    if (nk !== null) this.recordNonce(nk, now);
    this.helloSlot = { owner: ownerPub, blob: blobB64, exp: now + L.MBOX_TTL_MS };
    this.reserve(ownerPub, h, now);
    for (const { ws, a } of this.authed()) {
      if (a.p === ownerPub && !a.ow) {
        a.ow = true;
        ws.serializeAttachment(a);
      }
      if (!a.ow) send(ws, { type: "hello", owner_pub: ownerPub, blob: blobB64 });
    }
    return ok();
  }

  // fromOwner: posted on the owner's socket (its own budget and blob places); src: the sender's source otherwise.
  doPut(to, blobB64, slot, now, src, fromOwner) {
    this.purge(now);
    const who = fromOwner ? OWNER : src;
    if (fromOwner ? !this.writes.hit("own", now, MIN, L.MBOX_OWNER_WRITES_PER_MIN) : !this.admitWrite(src, now)) {
      return err(429, "mbox_rate");
    }
    let id = slot ? this.slots.get(slot) : undefined;
    if (id && !this.blobs.has(id)) id = undefined;
    if (id && this.blobs.get(id).src !== who) id = undefined; // a slot is its sender's own
    if (!id) {
      if (fromOwner) {
        if (this.liveCount((b) => b.src === OWNER) >= L.MBOX_OWNER_LIVE) return err(429, "mbox_full");
      } else if (
        this.liveCount((b) => b.src !== OWNER) >= L.MBOX_LIVE ||
        this.liveCount((b) => b.src === src) >= L.MBOX_LIVE_PER_SRC
      ) {
        return err(429, "mbox_full");
      }
      id = b64uEncode(randomBytes(16));
      if (slot) this.slots.set(slot, id);
    }
    const entry = { to, blob: blobB64, exp: now + L.MBOX_TTL_MS, slot, src: who };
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

  put({ src, body }) {
    this.wake();
    this.mbox ??= b64uEncode(body.mbox);
    return this.doPut(body.to, b64uEncode(body.blob), body.slot ? b64uEncode(body.slot) : undefined, this.now(), src ?? "?", false);
  }

  fetchTag({ body }) {
    this.wake();
    this.mbox ??= b64uEncode(body.mbox);
    const now = this.now();
    this.purge(now);
    const tag = b64uEncode(body.tag);
    const blobs = [];
    for (const [id, b] of this.blobs) if (b.to === tag) blobs.push({ id, blob: b.blob });
    const hello = this.helloSlot ? { owner_pub: this.helloSlot.owner, blob: this.helloSlot.blob } : null;
    return ok({ hello, blobs });
  }

  async hello({ src, body }) {
    this.wake();
    const owner = b64uEncode(body.owner_pub);
    this.mbox ??= b64uEncode(body.mbox);
    const h = await resvHash(this.mbox, owner);
    const now = this.now();
    const nk = `${owner}.${b64uEncode(body.nonce)}`;
    return this.seenNonce(nk, now) ?? this.doHello(owner, b64uEncode(body.blob), now, src ?? "?", h, nk);
  }

  take({ body }) {
    this.wake();
    this.mbox ??= b64uEncode(body.mbox);
    const now = this.now();
    const owner = b64uEncode(body.owner_pub);
    const nk = `${owner}.${b64uEncode(body.nonce)}`;
    const e = this.seenNonce(nk, now);
    if (e) return e;
    if (this.owner(now) !== owner) return err(403, "not_owner");
    const full = this.nonceFull();
    if (full) return full;
    this.recordNonce(nk, now);
    return this.doTake(owner, now);
  }

  // POST /v1/relay/host (PROTOCOL 11): a host relay token only for the slot's owner (the live hello's key, or an open owner socket's).
  relayHost({ body }) {
    this.wake();
    this.mbox ??= b64uEncode(body.mbox);
    const now = this.now();
    const owner = b64uEncode(body.owner_pub);
    const nk = `${owner}.${b64uEncode(body.nonce)}`;
    const e = this.seenNonce(nk, now);
    if (e) return e;
    if (this.owner(now) !== owner) return err(403, "not_owner");
    const full = this.nonceFull();
    if (full) return full;
    this.recordNonce(nk, now);
    return ok({});
  }

  // ---------------- sockets ----------------

  async fetch(request) {
    this.wake();
    const now = this.now();
    this.sweep();
    const src = this.srcId(request.headers.get("nw-src") || "?");
    const m = b64uExact(request.headers.get("nw-mbox") || "", 16);
    if (m) this.mbox ??= b64uEncode(m);
    if ((this.bans.get(src) ?? 0) > now) return new Response('{"error":"banned"}', { status: 429 });
    const all = [...this.bySid.values()].map((ws) => ws.deserializeAttachment()).filter(Boolean);
    if (all.length >= L.MBOX_SOCKETS + L.MBOX_SOCKETS_DOOR || all.filter((a) => a.src === src).length >= L.MBOX_SOCKETS_PER_SRC) {
      return new Response('{"error":"mbox_sockets"}', { status: 429 });
    }
    const pair = new WebSocketPair();
    const server = pair[1];
    const a = newAttachment(now);
    a.src = src;
    a.m = this.mbox;
    this.ctx.acceptWebSocket(server);
    server.serializeAttachment(a);
    this.bySid.set(a.s, server);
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
      // Banned only after login: before it the sender is unknown (a web page in a visitor's browser, a CGNAT
      // neighbour), so only this socket closes.
      if (a.k) {
        if (this.bans.size > 10_000) for (const [k, t] of this.bans) if (t < now) this.bans.delete(k);
        this.bans.set(a.src ?? "?", now + L.BAN_MS);
      }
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
      return this.auth(ws, a, message);
    }
    if (typeof t !== "string" || !Object.hasOwn(FRAMES, t) || t === "auth") return send(ws, { type: "error", code: "unknown_type" });
    let f;
    try {
      f = parseChecked(message, FRAMES[t]);
    } catch (e) {
      return send(ws, { type: "error", code: e instanceof Invalid ? e.code : "bad_frame", ref: t });
    }
    let r;
    if (t === "hello") {
      const h = await resvHash(this.mbox ?? a.m, a.p);
      await this.held();
      if (!this.live(a)) return; // closed meanwhile: no hello for an owner that is gone
      r = this.doHello(a.p, b64uEncode(f.blob), this.now(), a.src ?? "?", h);
    } else if (t === "put") {
      const owner = this.owner(now);
      r = this.doPut(f.to, b64uEncode(f.blob), f.slot ? b64uEncode(f.slot) : undefined, now, a.src ?? "?", a.ow && a.p === owner);
    } else r = this.doTake(a.p, now);
    if (r.status !== 200) return send(ws, { type: "error", code: r.body.error, ref: t });
    send(ws, { type: `${t}_ok`, ...r.body });
  }

  async auth(ws, a, message) {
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
    const pub = b64uEncode(f.sign_pub);
    const h = await resvHash(this.mbox ?? a.m, pub);
    await this.held();
    const now = this.now();
    // Closed (or timed out) meanwhile, or another auth frame on this socket got in first.
    if (!this.live(a) || !this.pending.has(a.s)) return;
    const owner = this.owner(now);
    // The owner: the live slot's key, or (no live owner) the key the slot is reserved for.
    const ow = owner ? owner === pub : !!this.reservation(now) && this.reservedFor(pub, h, now);
    if (!ow && this.authed().filter((x) => !x.a.ow).length >= L.MBOX_SOCKETS) {
      return this.drop(ws, a, CLOSE.MBOX_SOCKETS, "mbox_sockets");
    }
    a.k = b64uEncode(f.key_id);
    this.pending.delete(a.s);
    a.p = pub;
    a.n = null;
    a.tag = f.tag ? b64uEncode(f.tag) : null;
    a.ow = ow;
    ws.serializeAttachment(a);
    if (ow && !owner) this.reserve(pub, h, now);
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

  async testHook(op, arg) {
    if (this.env.NW_TEST !== "1") throw new Error("test hooks off");
    if (op === "clock") this.clock = arg;
    else if (op === "sweep") this.sweep();
    else if (op === "nonceCap") this.nonceCap = arg ?? L.MBOX_NONCE_CAP;
    else if (op === "hold") this.hold = arg ?? 0;
    else if (op === "state") {
      this.purge(this.now());
      return {
        blobs: this.blobs.size,
        hello: !!this.helloSlot,
        sockets: this.ctx.getWebSockets().length,
        resv: !!this.reservation(this.now()),
        nonces: this.nonces.size,
        authed: this.authed().length,
      };
    } else if (op === "storage") return Object.fromEntries(await this.ctx.storage.list());
    return null;
  }
}
