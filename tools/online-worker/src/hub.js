// Hub: one Durable Object for identities, friend edges, blocks, requests, join counters and player statistics
// (SQLite: the only things stored), and for presence sockets, status fan-out, invites, lobby rows and lobby asks
// (memory only). Client addresses arrive as keys (src/ip.js): `ip` = an IPv4 address or IPv6 /64 (per-address caps),
// `src` = an IPv4 address or IPv6 /56 (registrations, per-source shares); memory only, never stored. A presence
// socket keeps only a keyed hash of its two (`addrTag`) in its attachment, so the per-address and per-source socket caps
// hold after the Hub hibernates; it goes with the socket. The hash key is a random per-Hub key (table addrkey).

import { DurableObject } from "cloudflare:workers";
import { b64uEncode, b64uExact, randomBytes } from "./bytes.js";
import { hmacSha256, friendSymbols, formatFriendCode, parseFriendCode, verifySig, wsSigMessage, lobbySessMessage } from "./nwcrypto.js";
import { T, opt, Invalid, parseChecked } from "./validate.js";
import { cleanLabel } from "./text.js";
import { CLOSE, newAttachment, frameBytes, takeToken, send, closeWs, Window } from "./sockets.js";
import * as L from "./limits.js";
import { PlayerStats, STATS_SCHEMA, isoDay } from "./stats.js";
import { workBase, workNeed, workDayOk } from "./work.js";
import { BroadcastStore } from "./broadcast.js";

const HOUR = 3_600_000;
const DAY = 86_400_000;

const SCHEMA = `
CREATE TABLE IF NOT EXISTS ids (key_id TEXT PRIMARY KEY, sign_pub TEXT NOT NULL, dh_pub TEXT NOT NULL,
  dh_sig TEXT NOT NULL, code TEXT NOT NULL UNIQUE, day INTEGER NOT NULL, seen INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS edges (owner TEXT NOT NULL, friend TEXT NOT NULL, since INTEGER NOT NULL, note TEXT,
  PRIMARY KEY (owner, friend));
CREATE TABLE IF NOT EXISTS reqs (src TEXT NOT NULL, dst TEXT NOT NULL, t INTEGER NOT NULL, note TEXT NOT NULL,
  PRIMARY KEY (src, dst));
CREATE INDEX IF NOT EXISTS reqs_dst ON reqs (dst);
CREATE INDEX IF NOT EXISTS reqs_t ON reqs (t);
CREATE TABLE IF NOT EXISTS blocks (owner TEXT NOT NULL, blocked TEXT NOT NULL, PRIMARY KEY (owner, blocked));
CREATE TABLE IF NOT EXISTS addrkey (k BLOB NOT NULL);
CREATE TABLE IF NOT EXISTS joinstats (day TEXT NOT NULL, outcome TEXT NOT NULL, n INTEGER NOT NULL,
  PRIMARY KEY (day, outcome));
`;

const b16 = T.bytes(16);
const frameBlob = T.blob(L.BLOB_MIN, L.BLOB_MAX);
const type = T.text(/^[a-z_]{1,16}$/, 16);

const ROW = {
  row_id: b16,
  route: T.oneOf(["internet", "vpn"]),
  pw: T.bool(),
  salt: opt(b16),
  players: T.int(1, 8),
  max: T.int(2, 8),
  build: T.text(/^[\x21-\x7e]{1,64}$/, 64),
  mods: T.rawText(256),
  name: opt(T.text(/^[A-Za-z0-9_-]{1,16}$/, 16)),
  rand: T.bool(),
  rules: T.list(T.int(0, 255), 32),
  area: T.int(0, 0xffffffff),
  phase: T.int(0, 255),
  ng: T.int(0, 99),
  sess_pub: T.bytes(65),
  sess_sig: T.bytes(64),
};

const FRAMES = {
  auth: { type, key_id: b16, sig: T.bytes(64) },
  status: { type, hidden: opt(T.bool()), body: opt(T.blob(L.BLOB_MIN, L.STATUS_BODY_MAX)), wraps: opt(T.blob(0, L.WRAPS_PER_FRAME * L.WRAP_ENTRY)) },
  status_more: { type, wraps: T.blob(L.WRAP_ENTRY, L.WRAPS_PER_FRAME * L.WRAP_ENTRY) },
  invite: { type, to: b16, blob: frameBlob },
  lobby_set: { type, row: T.object(ROW) },
  lobby_clear: { type },
  ask: { type, ask: b16, row: b16, blob: frameBlob },
  ask_msg: { type, ask: b16, blob: frameBlob },
  ask_reply: { type, ask: b16, blob: frameBlob, end: opt(T.bool()) },
  ask_end: { type, ask: b16 },
};

const ok = (body = {}) => ({ status: 200, body });
const err = (status, code) => ({ status, body: { error: code } });
const day = (ms) => Math.floor(ms / DAY);
// Calendar month number (UTC): the precision of an identity's "last seen" (one write a month at most).
const month = (ms) => {
  const d = new Date(ms);
  return d.getUTCFullYear() * 12 + d.getUTCMonth();
};

export class Hub extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.sql = ctx.storage.sql;
    this.sql.exec(SCHEMA);
    this.sql.exec(STATS_SCHEMA);
    // ids.seen (month last seen) came after the first deploy: older rows count as seen now.
    if (!this.sql.exec("PRAGMA table_info(ids)").toArray().some((c) => c.name === "seen")) {
      this.sql.exec("ALTER TABLE ids ADD COLUMN seen INTEGER NOT NULL DEFAULT 0");
    }
    this.sql.exec("CREATE INDEX IF NOT EXISTS ids_day ON ids (day); CREATE INDEX IF NOT EXISTS ids_seen ON ids (seen);");
    this.sql.exec("UPDATE ids SET seen = ? WHERE seen = 0", month(Date.now()));
    let key = this.sql.exec("SELECT k FROM addrkey LIMIT 1").toArray()[0]?.k;
    if (!key) {
      key = randomBytes(32);
      this.sql.exec("INSERT INTO addrkey (k) VALUES (?)", key);
    }
    this.addrKey = new Uint8Array(key);
    this.clock = 0;
    this.hold = 0; // test hook: ms to wait after each signature check (NW_TEST only)
    this.nonces = new Map(); // "key.nonce" -> expiry, registered keys only (begin)
    this.nonceCap = L.NONCE_CAP;
    this.nonceFullSweep = 0;
    this.regBySrc = new Map(); // src -> { day, n }
    this.regDay = null; // { day, n }: new identities today, all sources
    this.powBase = workBase(env); // registration work: the floor in bits (limits.js POW_BITS)
    this.maintDay = null; // UTC day the daily clean-up last ran (memory)
    this.reqSweep = 0; // last expiry sweep of pending requests (memory)
    this.joins = new Map(); // "day|outcome" -> { n, last }: join statistics not yet written
    this.statsByIp = new Map();
    this.windows = new Window(); // request, invite, ask and gate counters
    this.bans = new Map();
    this.ipSockets = new Map();
    this.wsIp = new Map(); // sid -> addrTag(ip), also in the socket's attachment (a.i)
    this.wsSrc = new Map(); // sid -> addrTag(src), also in the socket's attachment (a.p)
    this.bySid = new Map(); // sid -> ws
    this.byKey = new Map(); // key -> Set(sid)
    this.onlineShown = null; // the `online` count last handed to sockets (memory only), and when it last changed
    this.onlineAt = 0;
    this.status = new Map(); // key -> { hidden, body, wraps: Map(friend -> wrap) }
    this.friendCache = new Map();
    this.pubs = new Map(); // key -> { sign_pub, code }
    this.rows = new Map(); // row id -> row
    this.rowByHost = new Map();
    this.asks = new Map();
    this.closed = new Set();
    this.pending = new Map(); // sid -> opened ms, sockets not yet authenticated
    this.dev = { ws_in: 0, ws_out: 0, rpc: 0, resync: 0, join_writes: 0, nonce_full: 0 };
    this.players = new PlayerStats(ctx, this.sql, () => this.now(), () => this.byKey, env.STATS_SALT_KEY);
    this.bcast = new BroadcastStore(this.sql); // the owner's broadcast (PROTOCOL 12; src/broadcast.js)
    let existing = 0;
    for (const ws of ctx.getWebSockets()) {
      const a = ws.deserializeAttachment();
      if (!a) continue;
      existing++;
      this.bySid.set(a.s, ws);
      if (a.k) this.index(a.k, a.s);
      else this.pending.set(a.s, a.o);
      if (a.i !== undefined) {
        this.wsIp.set(a.s, a.i);
        this.wsSrc.set(a.s, a.p ?? a.i);
        this.ipSockets.set(a.i, (this.ipSockets.get(a.i) ?? 0) + 1);
      }
      // A lobby row rides on its host's socket attachment (runtime memory, never storage), so a Hub that went idle and
      // lost its memory still lists it on the request that wakes it, with its address tag for the per-IP row count.
      if (a.k && a.row) {
        this.rows.set(a.row.row_id, { host: a.k, sid: a.s, ip: a.i, pub: a.row });
        this.rowByHost.set(a.k, a.row.row_id);
      }
    }
    this.needResync = existing > 0;
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair('{"type":"ping"}', '{"type":"pong"}'));
  }

  now() {
    return Date.now() + this.clock;
  }

  // After a restart with sockets still open (hibernation, eviction, deploy), memory is empty: ask every
  // authenticated launcher to send its status and lobby row again.
  wake() {
    if (!this.needResync) return;
    this.needResync = false;
    this.dev.resync++;
    for (const [, sids] of this.byKey) for (const sid of sids) this.sendSid(sid, { type: "resync" });
  }

  index(key, sid) {
    let set = this.byKey.get(key);
    if (!set) this.byKey.set(key, (set = new Set()));
    set.add(sid);
  }

  // The `online` frame (PROTOCOL 3.2): every socket holds `onlineShown`. It follows the live count (byKey.size, the
  // stats' online_now) at most once a minute, and only when it changed; it moves only inside events that already
  // run (no timer, no alarm), so a sleeping object is never woken for it. A new socket gets the shown value.
  onlineSync(now, newSid) {
    const n = this.byKey.size;
    // A socket that joins when nobody else is here (shown 0, or only its own identity open) is told the live count at
    // once: the other sockets are at most its own identity's, so this is no broadcast to others, and it never sees 0.
    const alone = newSid && n !== this.onlineShown && (this.onlineShown === 0 || n === 1);
    if (this.onlineShown === null || alone || (n !== this.onlineShown && now - this.onlineAt >= L.ONLINE_MIN_MS)) {
      const changed = this.onlineShown !== null;
      this.onlineShown = n;
      this.onlineAt = now;
      if (changed) {
        for (const [, sids] of this.byKey) for (const sid of sids) this.sendSid(sid, { type: "online", n });
        return;
      }
    }
    if (newSid) this.sendSid(newSid, { type: "online", n: this.onlineShown });
  }

  sendSid(sid, obj) {
    const ws = this.bySid.get(sid);
    if (ws && send(ws, obj)) this.dev.ws_out++;
  }

  sendKey(key, obj) {
    const set = this.byKey.get(key);
    if (set) for (const sid of set) this.sendSid(sid, obj);
  }

  // ---------------- identities and friends (signed HTTP calls) ----------------

  // Replay memory: "key.nonce" -> expiry. Entries go in with a constant TTL (re-set ones are deleted first), so the
  // Map's order is expiry order and the sweep stops at the first live entry. If the clock ever steps back that order
  // breaks; a full pass at the cap (at most once a second) covers it.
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

  recordNonce(who) {
    const k = `${who.keyB64}.${who.nonceB64}`;
    this.nonces.delete(k);
    this.nonces.set(k, this.now() + L.NONCE_TTL_MS);
  }

  pub(key) {
    let p = this.pubs.get(key);
    if (!p) {
      const row = this.sql.exec("SELECT sign_pub, code, day, seen FROM ids WHERE key_id = ?", key).toArray()[0];
      if (!row) return null;
      p = { sign_pub: row.sign_pub, code: row.code, day: row.day, seen: row.seen };
      if (this.pubs.size > 20_000) this.pubs.clear();
      this.pubs.set(key, p);
    }
    return p;
  }

  // The identity was used this month (a signed call or a socket login): one write a month at most.
  touch(key, p) {
    const m = month(this.now());
    if (p.seen === m) return;
    p.seen = m;
    this.sql.exec("UPDATE ids SET seen = ? WHERE key_id = ?", m, key);
  }

  // Clean-ups without timers: pending requests older than 30 days (swept at most once a minute), and once a UTC day
  // the identities unseen for 12 full months with their edges, requests and blocks.
  maintain() {
    const now = this.now();
    if (now - this.reqSweep >= 60_000 || now < this.reqSweep) {
      this.reqSweep = now;
      this.sql.exec("DELETE FROM reqs WHERE t <= ?", now - L.REQ_TTL_MS);
    }
    const d = day(now);
    if (d === this.maintDay) return;
    this.maintDay = d;
    const cut = month(now) - L.IDS_UNSEEN_MONTHS;
    if (!this.sql.exec("SELECT 1 FROM ids WHERE seen < ? LIMIT 1", cut).toArray().length) return;
    const old = "SELECT key_id FROM ids WHERE seen < ?";
    this.ctx.storage.transactionSync(() => {
      this.sql.exec(`DELETE FROM edges WHERE owner IN (${old}) OR friend IN (${old})`, cut, cut);
      this.sql.exec(`DELETE FROM reqs WHERE src IN (${old}) OR dst IN (${old})`, cut, cut);
      this.sql.exec(`DELETE FROM blocks WHERE owner IN (${old}) OR blocked IN (${old})`, cut, cut);
      this.sql.exec("DELETE FROM ids WHERE seen < ?", cut);
    });
    this.pubs.clear();
    this.friendCache.clear();
  }

  // Common entry (the Worker has checked the signature): replay check, then, unless registering, a registered identity
  // with this key, then the nonce cap; only then is the nonce recorded, so keys that are not registered leave nothing
  // in memory. `register` records its nonce itself, once the identity exists.
  begin(who, registering = false) {
    this.dev.rpc++;
    this.wake();
    this.maintain();
    const now = this.now();
    this.sweepNonces(now);
    if ((this.nonces.get(`${who.keyB64}.${who.nonceB64}`) ?? 0) > now) return err(409, "replay");
    let p = null;
    if (!registering) {
      p = this.pub(who.keyB64);
      if (!p || p.sign_pub !== b64uEncode(who.signPub)) return err(403, "not_registered");
    }
    // Full: refuse rather than forget live nonces (a forgotten one could be replayed). Retryable like the Worker's.
    if (this.nonces.size >= this.nonceCap) {
      this.dev.nonce_full++;
      return err(429, "rate_limited");
    }
    if (registering) return null;
    this.recordNonce(who);
    this.touch(who.keyB64, p);
    return null;
  }

  async register(who) {
    const e = this.begin(who, true);
    if (e) return e;
    const key = who.keyB64;
    const signPub = b64uEncode(who.signPub);
    const dhPub = b64uEncode(who.body.dh_pub);
    const symbols = await friendSymbols(who.signPub);
    const existing = this.sql.exec("SELECT dh_pub, code FROM ids WHERE key_id = ?", key).toArray()[0];
    if (existing) {
      if (existing.dh_pub !== dhPub) return err(409, "exists");
      this.recordNonce(who);
      return ok({ key_id: key, code: formatFriendCode(existing.code), existing: true });
    }
    if (this.sql.exec("SELECT 1 FROM ids WHERE code = ?", symbols).toArray().length) return err(409, "code_taken");
    const now = this.now();
    const d = day(now);
    // The global ceiling: past it no new identity until 00:00 UTC (known keys above still answer).
    if (this.regDay?.day !== d) this.regDay = { day: d, n: this.sql.exec("SELECT COUNT(*) AS n FROM ids WHERE day = ?", d).one().n };
    if (this.regDay.n >= L.REG_PER_DAY_ALL) return err(429, "register_limit");
    const src = who.src ?? who.ip;
    const reg = this.regBySrc.get(src);
    const n = reg && reg.day === d ? reg.n : 0;
    if (n >= L.REG_PER_IP_DAY) return err(429, "register_limit");
    // The work a new identity brings (1.13): made for today, and enough for how many were made today. The Worker
    // counted its bits; the refusal names what is needed now, so a launcher follows any change of the numbers.
    const need = workNeed(this.powBase, this.regDay.n);
    if (need > 0 && !(who.pow && who.pow.bits >= need && workDayOk(who.pow.day, now))) {
      return { status: 428, body: { error: "pow_required", pow: { bits: need, day: d } } };
    }
    if (this.regBySrc.size > 50_000) this.regBySrc.clear();
    this.regBySrc.set(src, { day: d, n: n + 1 });
    this.regDay.n++;
    this.sql.exec(
      "INSERT INTO ids (key_id, sign_pub, dh_pub, dh_sig, code, day, seen) VALUES (?, ?, ?, ?, ?, ?, ?)",
      key, signPub, dhPub, b64uEncode(who.body.dh_sig), symbols, d, month(now),
    );
    this.recordNonce(who);
    return { status: 201, body: { key_id: key, code: formatFriendCode(symbols), existing: false } };
  }

  lookup(who) {
    const e = this.begin(who);
    if (e) return e;
    const symbols = parseFriendCode(who.body.code);
    if (!symbols) return err(400, "bad_code");
    const row = this.sql.exec("SELECT key_id, sign_pub, dh_pub, dh_sig FROM ids WHERE code = ?", symbols).toArray()[0];
    if (!row) return err(404, "unknown_code");
    return ok({ key_id: row.key_id, sign_pub: row.sign_pub, dh_pub: row.dh_pub, dh_sig: row.dh_sig });
  }

  friends(key) {
    let set = this.friendCache.get(key);
    if (!set) {
      set = new Set(this.sql.exec("SELECT friend FROM edges WHERE owner = ?", key).toArray().map((r) => r.friend));
      if (this.friendCache.size > 20_000) this.friendCache.clear();
      this.friendCache.set(key, set);
    }
    return set;
  }

  isBlocked(owner, other) {
    return this.sql.exec("SELECT 1 FROM blocks WHERE owner = ? AND blocked = ?", owner, other).toArray().length > 0;
  }

  friendCount(key) {
    return this.sql.exec("SELECT COUNT(*) AS n FROM edges WHERE owner = ?", key).one().n;
  }

  makeFriends(a, b, noteForA, noteForB) {
    const d = day(this.now());
    this.sql.exec("DELETE FROM reqs WHERE (src = ? AND dst = ?) OR (src = ? AND dst = ?)", a, b, b, a);
    this.sql.exec("INSERT OR REPLACE INTO edges (owner, friend, since, note) VALUES (?, ?, ?, ?)", a, b, d, noteForA);
    this.sql.exec("INSERT OR REPLACE INTO edges (owner, friend, since, note) VALUES (?, ?, ?, ?)", b, a, d, noteForB);
    this.friendCache.delete(a);
    this.friendCache.delete(b);
    this.sendKey(a, { type: "friends_changed" });
    this.sendKey(b, { type: "friends_changed" });
  }

  request(who) {
    const e = this.begin(who);
    if (e) return e;
    const me = who.keyB64;
    const to = b64uEncode(who.body.to);
    const note = b64uEncode(who.body.note);
    if (to === me) return err(400, "self");
    if (!this.pub(to)) return err(404, "unknown_identity");
    if (this.isBlocked(me, to)) return err(409, "you_blocked");
    if (this.friends(me).has(to)) return ok({ state: "friends" });
    // A block on the other side drops the request silently: the answer is the same as for a delivered one.
    if (this.isBlocked(to, me)) return ok({ state: "pending" });
    const theirs = this.sql.exec("SELECT note FROM reqs WHERE src = ? AND dst = ?", to, me).toArray()[0];
    if (theirs) {
      if (this.friendCount(me) >= L.FRIENDS_MAX || this.friendCount(to) >= L.FRIENDS_MAX) return err(409, "friend_cap");
      this.makeFriends(me, to, theirs.note, note);
      return ok({ state: "friends" });
    }
    if (this.sql.exec("SELECT 1 FROM reqs WHERE src = ? AND dst = ?", me, to).toArray().length) {
      this.sql.exec("UPDATE reqs SET note = ? WHERE src = ? AND dst = ?", note, me, to);
      return ok({ state: "pending" });
    }
    if (this.friendCount(me) >= L.FRIENDS_MAX) return err(409, "friend_cap");
    const now = this.now();
    // In-memory windows, never lower than the pending requests the table still holds.
    const stored = (span) => this.sql.exec("SELECT COUNT(*) AS n FROM reqs WHERE src = ? AND t > ?", me, now - span).one().n;
    const hour = Math.max(this.windows.count(`rq:${me}`, now, HOUR), stored(HOUR));
    const dayCount = Math.max(this.windows.count(`rq:${me}`, now, DAY), stored(DAY));
    if (hour >= L.REQ_PER_HOUR || dayCount >= L.REQ_PER_DAY) return err(429, "request_limit");
    if (this.sql.exec("SELECT COUNT(*) AS n FROM reqs WHERE dst = ?", to).one().n >= L.PENDING_IN_MAX) {
      return err(429, "target_full");
    }
    // Cheap lockouts: identities younger than 7 days hold at most 10 of the 50 places, and one source sends at most
    // 3 new requests to one target a day, so a few fresh identities cannot keep a target's list full.
    const youngFrom = day(now) - L.YOUNG_DAYS;
    if (this.pub(me).day > youngFrom) {
      const young = this.sql
        .exec("SELECT COUNT(*) AS n FROM reqs r JOIN ids i ON i.key_id = r.src WHERE r.dst = ? AND i.day > ?", to, youngFrom)
        .one().n;
      if (young >= L.PENDING_IN_YOUNG) return err(429, "target_full");
    }
    const perSrc = `rs:${to}:${who.src ?? who.ip}`;
    if (this.windows.count(perSrc, now, DAY) >= L.REQ_PER_SRC_TARGET_DAY) return err(429, "request_limit");
    this.windows.add(perSrc, now);
    this.windows.add(`rq:${me}`, now);
    this.sql.exec("INSERT INTO reqs (src, dst, t, note) VALUES (?, ?, ?, ?)", me, to, now, note);
    this.sendKey(to, { type: "friends_changed" });
    return ok({ state: "pending" });
  }

  accept(who) {
    const e = this.begin(who);
    if (e) return e;
    const me = who.keyB64;
    const from = b64uEncode(who.body.from);
    const req = this.sql.exec("SELECT note FROM reqs WHERE src = ? AND dst = ?", from, me).toArray()[0];
    if (!req) return err(404, "no_request");
    if (this.friendCount(me) >= L.FRIENDS_MAX || this.friendCount(from) >= L.FRIENDS_MAX) return err(409, "friend_cap");
    this.makeFriends(me, from, req.note, b64uEncode(who.body.note));
    return ok({ state: "friends" });
  }

  // The caller's new note (its name after a rename) for friends: it replaces the note each named friend's list
  // holds for the caller. Entries that name no friend are skipped. Nobody is told: a friend who is online has the
  // name from the caller's status, and the note is what its next list shows while the caller is away.
  notes(who) {
    const e = this.begin(who);
    if (e) return e;
    const me = who.keyB64;
    const now = this.now();
    if (!this.windows.hit(`nt:${me}`, now, HOUR, L.NOTE_CALLS_PER_HOUR)) return err(429, "note_limit");
    const mine = this.friends(me);
    let updated = 0;
    for (const n of who.body.notes) {
      const to = b64uEncode(n.to);
      if (!mine.has(to)) continue;
      this.sql.exec("UPDATE edges SET note = ? WHERE owner = ? AND friend = ?", b64uEncode(n.note), to, me);
      updated++;
    }
    return ok({ updated });
  }

  decline(who) {
    const e = this.begin(who);
    if (e) return e;
    this.sql.exec("DELETE FROM reqs WHERE src = ? AND dst = ?", b64uEncode(who.body.from), who.keyB64);
    return ok();
  }

  unfriend(me, other) {
    this.sql.exec("DELETE FROM edges WHERE (owner = ? AND friend = ?) OR (owner = ? AND friend = ?)", me, other, other, me);
    this.sql.exec("DELETE FROM reqs WHERE (src = ? AND dst = ?) OR (src = ? AND dst = ?)", me, other, other, me);
    this.friendCache.delete(me);
    this.friendCache.delete(other);
    this.status.get(me)?.wraps?.delete(other);
    this.status.get(other)?.wraps?.delete(me);
    this.sendKey(me, { type: "offline", from: other });
    this.sendKey(other, { type: "offline", from: me });
    this.sendKey(me, { type: "friends_changed" });
    this.sendKey(other, { type: "friends_changed" });
  }

  remove(who) {
    const e = this.begin(who);
    if (e) return e;
    this.unfriend(who.keyB64, b64uEncode(who.body.key_id));
    return ok();
  }

  block(who) {
    const e = this.begin(who);
    if (e) return e;
    const other = b64uEncode(who.body.key_id);
    if (other === who.keyB64) return err(400, "self");
    if (!this.pub(other)) return err(404, "unknown_identity");
    this.unfriend(who.keyB64, other);
    this.sql.exec("INSERT OR IGNORE INTO blocks (owner, blocked) VALUES (?, ?)", who.keyB64, other);
    return ok();
  }

  unblock(who) {
    const e = this.begin(who);
    if (e) return e;
    this.sql.exec("DELETE FROM blocks WHERE owner = ? AND blocked = ?", who.keyB64, b64uEncode(who.body.key_id));
    return ok();
  }

  list(who) {
    const e = this.begin(who);
    if (e) return e;
    const me = who.keyB64;
    const friends = this.sql
      .exec(
        `SELECT e.friend AS key_id, e.since, e.note, i.sign_pub, i.dh_pub, i.dh_sig FROM edges e
         JOIN ids i ON i.key_id = e.friend WHERE e.owner = ? ORDER BY e.since, e.friend`,
        me,
      )
      .toArray()
      .map((r) => ({ key_id: r.key_id, sign_pub: r.sign_pub, dh_pub: r.dh_pub, dh_sig: r.dh_sig, since: r.since * DAY, note: r.note ?? null }));
    const incoming = this.sql
      .exec(
        `SELECT r.src AS key_id, r.t, r.note, i.sign_pub, i.dh_pub, i.dh_sig FROM reqs r
         JOIN ids i ON i.key_id = r.src WHERE r.dst = ? ORDER BY r.t`,
        me,
      )
      .toArray();
    const outgoing = this.sql.exec("SELECT dst AS key_id, t FROM reqs WHERE src = ? ORDER BY t", me).toArray();
    const blocked = this.sql.exec("SELECT blocked FROM blocks WHERE owner = ?", me).toArray().map((r) => r.blocked);
    return ok({ friends, incoming, outgoing, blocked });
  }

  // ---------------- join statistics ----------------

  // Counted in memory: a (day, outcome) count is written at once when its last write is a minute old, else it waits
  // for the next call after that minute, a statistics read or a new day. At most one row write a minute per outcome,
  // however many calls arrive; a restart loses at most the last minute's counts.
  async statJoin({ ip, body }) {
    this.dev.rpc++;
    this.wake();
    await this.players.tick();
    const now = this.now();
    const d = day(now);
    const s = this.statsByIp.get(ip);
    const n = s && s.day === d ? s.n : 0;
    if (n >= L.STATS_PER_IP_DAY) return err(429, "stats_limit");
    if (this.statsByIp.size > 50_000) this.statsByIp.clear();
    this.statsByIp.set(ip, { day: d, n: n + 1 });
    const k = `${isoDay(now)}|${body.outcome}`;
    let j = this.joins.get(k);
    if (!j) this.joins.set(k, (j = { n: 0, last: -Infinity }));
    j.n++;
    this.flushJoins(now, false);
    return ok();
  }

  flushJoins(now, all) {
    const today = isoDay(now);
    for (const [k, j] of this.joins) {
      const [d, outcome] = k.split("|");
      if (!all && d === today && now - j.last < L.JOIN_FLUSH_MS) continue;
      if (j.n > 0) {
        this.sql.exec(
          "INSERT INTO joinstats (day, outcome, n) VALUES (?, ?, ?) ON CONFLICT (day, outcome) DO UPDATE SET n = n + excluded.n",
          d, outcome, j.n,
        );
        this.dev.join_writes++;
        j.n = 0;
        j.last = now;
      }
      if (d !== today) this.joins.delete(k);
    }
  }

  // GET /v1/stats (the Worker checks the token first): players now, per day and week, all-time highs, join outcomes.
  async stats() {
    this.dev.rpc++;
    this.wake();
    await this.players.tick();
    this.flushJoins(this.now(), true);
    return this.players.report();
  }

  // POST /v1/admin/broadcast (PROTOCOL 12; the Worker checked the token, the shape and the owner's signature): stores
  // the broadcast (msg) or clears it (null), and sends the change once to every authenticated socket. `sent` = sockets.
  setBroadcast(msg) {
    this.dev.rpc++;
    this.wake();
    const had = this.bcast.current(this.now()) !== null;
    this.bcast.set(msg);
    let sent = 0;
    if (msg || had) {
      for (const [, sids] of this.byKey) {
        for (const sid of sids) {
          this.sendSid(sid, { type: "broadcast", msg });
          sent++;
        }
      }
    }
    return { sent };
  }

  // ---------------- lobby list ----------------

  lobbyList() {
    this.dev.rpc++;
    this.wake();
    this.purgeAsks();
    const rows = [];
    for (const r of this.rows.values()) rows.push(r.pub);
    return { rows, server_ms: this.now() };
  }

  // ---------------- presence sockets ----------------

  async fetch(request) {
    this.dev.rpc++;
    this.wake();
    this.sweep();
    await this.players.tick();
    const ip = await this.addrTag(request.headers.get("nw-ip") || "?");
    const src = await this.addrTag(request.headers.get("nw-src") || request.headers.get("nw-ip") || "?");
    const now = this.now();
    if ((this.ipSockets.get(ip) ?? 0) >= L.SOCKETS_PER_IP) return new Response('{"error":"too_many_sockets"}', { status: 429 });
    const pair = new WebSocketPair();
    const server = pair[1];
    const a = newAttachment(now);
    a.i = ip;
    a.p = src;
    this.ctx.acceptWebSocket(server);
    server.serializeAttachment(a);
    this.bySid.set(a.s, server);
    this.wsIp.set(a.s, ip);
    this.wsSrc.set(a.s, src);
    this.ipSockets.set(ip, (this.ipSockets.get(ip) ?? 0) + 1);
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
    this.purgeAsks();
  }

  // Only an identity is banned. Before login the sender is unknown (a web page in a visitor's browser, a CGNAT
  // neighbour): only that socket closes, its address is never banned.
  ban(a, now) {
    if (!a.k) return;
    this.bans.set(`k:${a.k}`, now + L.BAN_MS);
    if (this.bans.size > 10_000) for (const [k, t] of this.bans) if (t < now) this.bans.delete(k);
  }

  async webSocketMessage(ws, message) {
    this.wake();
    this.sweep();
    await this.players.tick();
    this.dev.ws_in++;
    const a = ws.deserializeAttachment();
    if (!a || this.closed.has(a.s)) return;
    const now = this.now();
    if (a.k) this.onlineSync(now, null);
    const size = frameBytes(message);
    if (size < 0) return this.drop(ws, a, CLOSE.UNSUPPORTED, "binary");
    if (size > L.FRAME_CAP || !takeToken(a, now)) {
      this.ban(a, now);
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
      if (t !== "auth") return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_required");
      if (now - a.o > L.AUTH_DEADLINE_MS) return this.drop(ws, a, CLOSE.AUTH_TIMEOUT, "auth_timeout");
      return this.auth(ws, a, message, now);
    }
    if (typeof t !== "string" || !Object.hasOwn(FRAMES, t) || t === "auth") return send(ws, { type: "error", code: "unknown_type" });
    let f;
    try {
      f = parseChecked(message, FRAMES[t]);
    } catch (e) {
      const code = e instanceof Invalid ? e.code : "bad_frame";
      return send(ws, { type: "error", code, ...(e.field ? { field: e.field } : {}), ref: t });
    }
    return this[`on_${t}`](ws, a, f, now);
  }

  async auth(ws, a, message, now) {
    let f;
    try {
      f = parseChecked(message, FRAMES.auth);
    } catch {
      return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_failed");
    }
    const key = b64uEncode(f.key_id);
    const p = this.pub(key);
    if (!p) return this.drop(ws, a, CLOSE.NOT_REGISTERED, "not_registered");
    const nonce = b64uExact(a.n, 32);
    const good = await verifySig(b64uExact(p.sign_pub, 65), f.sig, wsSigMessage(nonce, f.key_id));
    await this.held();
    // Closed (or timed out) during the check, or another auth frame on this socket got in first: nothing to index,
    // else a presence entry with no socket would keep its key "online" and its real socket's close never says offline.
    if (!this.live(a) || !this.pending.has(a.s)) return;
    if (!good) return this.drop(ws, a, CLOSE.AUTH_FAILED, "auth_failed");
    if ((this.bans.get(`k:${key}`) ?? 0) > now) return this.drop(ws, a, CLOSE.POLICY, "banned");
    this.touch(key, p);
    const mine = [...(this.byKey.get(key) ?? [])]
      .map((sid) => ({ sid, ws: this.bySid.get(sid) }))
      .filter((x) => x.ws)
      .map((x) => ({ ...x, a: x.ws.deserializeAttachment() }))
      .sort((x, y) => x.a.o - y.a.o);
    while (mine.length >= L.SOCKETS_PER_KEY) {
      const old = mine.shift();
      this.drop(old.ws, old.a, CLOSE.REPLACED, "replaced");
    }
    a.k = key;
    this.pending.delete(a.s);
    a.n = null;
    ws.serializeAttachment(a);
    this.index(key, a.s);
    send(ws, { type: "ready", server_ms: now, sockets: this.byKey.get(key).size });
    this.onlineSync(now, a.s);
    const bc = this.bcast.current(now);
    if (bc) this.sendSid(a.s, { type: "broadcast", msg: bc });
    // Statuses of online friends that carry a wrap for this identity.
    for (const f2 of this.friends(key)) {
      const st = this.status.get(f2);
      if (!st || st.hidden || !this.byKey.has(f2)) continue;
      const wrap = st.wraps.get(key);
      if (wrap) this.sendSid(a.s, { type: "status", from: f2, body: st.body, wrap });
    }
    // Statistics: a new identity online may raise the day's peak; the player counts once per day and week.
    if (this.byKey.get(key).size === 1) this.players.notePeak(now);
    await this.players.count(key, now);
  }

  // The socket is still open and known (not dropped, closed or errored). Checked after every await that precedes a
  // state change tied to the socket: its close event can run during the await.
  live(a) {
    return !!a && !this.closed.has(a.s) && this.bySid.has(a.s);
  }

  async held() {
    if (this.hold) await new Promise((r) => setTimeout(r, this.hold));
  }

  // Closes a socket and forgets it at once (the close event may come later or not at all).
  drop(ws, a, code, reason) {
    closeWs(ws, code, reason);
    this.forget(a);
  }

  // A keyed hash of an address key: equal for equal addresses, not the address. 12 bytes.
  async addrTag(v) {
    return b64uEncode((await hmacSha256(this.addrKey, new TextEncoder().encode(v))).subarray(0, 12));
  }

  forget(a) {
    if (!a || this.closed.has(a.s)) return;
    this.closed.add(a.s);
    this.pending.delete(a.s);
    if (this.closed.size > 10_000) this.closed.clear();
    this.bySid.delete(a.s);
    this.wsSrc.delete(a.s);
    const ip = this.wsIp.get(a.s);
    if (ip !== undefined) {
      this.wsIp.delete(a.s);
      const n = (this.ipSockets.get(ip) ?? 1) - 1;
      if (n > 0) this.ipSockets.set(ip, n);
      else this.ipSockets.delete(ip);
    }
    // lobby rows and asks bound to this socket
    for (const [id, r] of this.rows) if (r.sid === a.s) this.deleteRow(id);
    for (const [id, q] of this.asks) {
      if (q.guestSid === a.s) {
        this.asks.delete(id);
        this.sendSid(q.hostSid, { type: "ask_end", ask: id, code: "gone" });
      } else if (q.hostSid === a.s) {
        this.asks.delete(id);
        this.sendSid(q.guestSid, { type: "ask_end", ask: id, code: "gone" });
      }
    }
    if (!a.k) return;
    const set = this.byKey.get(a.k);
    if (!set) return;
    set.delete(a.s);
    if (set.size) return;
    this.byKey.delete(a.k);
    const st = this.status.get(a.k);
    this.status.delete(a.k);
    if (st && !st.hidden) for (const f of this.friends(a.k)) this.sendKey(f, { type: "offline", from: a.k });
  }

  async webSocketClose(ws, code) {
    this.wake();
    this.forget(ws.deserializeAttachment());
    this.onlineSync(this.now(), null);
    closeWs(ws, code === 1005 || code === 1006 ? 1000 : code, "");
  }

  async webSocketError(ws) {
    this.wake();
    this.forget(ws.deserializeAttachment());
  }

  // ---------------- frames ----------------

  unpackWraps(key, bytes, into) {
    if (bytes.length % L.WRAP_ENTRY !== 0) return false;
    const friends = this.friends(key);
    const added = [];
    for (let o = 0; o < bytes.length; o += L.WRAP_ENTRY) {
      const fk = b64uEncode(bytes.subarray(o, o + 16));
      if (!friends.has(fk)) continue; // wraps for non-friends are dropped
      into.set(fk, b64uEncode(bytes.subarray(o + 16, o + L.WRAP_ENTRY)));
      added.push(fk);
    }
    return added;
  }

  fanOut(key, st, targets) {
    for (const fk of targets) {
      if (this.byKey.has(fk)) this.sendKey(fk, { type: "status", from: key, body: st.body, wrap: st.wraps.get(fk) });
    }
  }

  on_status(ws, a, f) {
    const key = a.k;
    const was = this.status.get(key);
    if (f.hidden) {
      if (f.body || f.wraps) return send(ws, { type: "error", code: "bad_field", field: "hidden", ref: "status" });
      this.status.set(key, { hidden: true, body: null, wraps: new Map() });
      if (was && !was.hidden) for (const fk of this.friends(key)) this.sendKey(fk, { type: "offline", from: key });
      return;
    }
    if (!f.body) return send(ws, { type: "error", code: "missing_key", field: "body", ref: "status" });
    const st = { hidden: false, body: b64uEncode(f.body), wraps: new Map() };
    const added = this.unpackWraps(key, f.wraps ?? new Uint8Array(0), st.wraps);
    if (added === false) return send(ws, { type: "error", code: "bad_field", field: "wraps", ref: "status" });
    this.status.set(key, st);
    this.fanOut(key, st, added);
  }

  on_status_more(ws, a, f) {
    const st = this.status.get(a.k);
    if (!st || st.hidden) return send(ws, { type: "error", code: "no_status", ref: "status_more" });
    const fresh = new Map();
    const added = this.unpackWraps(a.k, f.wraps, fresh);
    if (added === false) return send(ws, { type: "error", code: "bad_field", field: "wraps", ref: "status_more" });
    for (const [k, v] of fresh) st.wraps.set(k, v);
    if (st.wraps.size > L.FRIENDS_MAX) return send(ws, { type: "error", code: "too_many_wraps", ref: "status_more" });
    this.fanOut(a.k, st, added);
  }

  on_invite(ws, a, f, now) {
    const to = b64uEncode(f.to);
    if (!this.windows.hit(`inv:${a.k}`, now, 600_000, L.INVITES_PER_10MIN)) {
      return send(ws, { type: "error", code: "invite_limit", ref: "invite" });
    }
    // Only between mutual friends (a block removes the edge); a hidden or offline recipient gets nothing. The sender
    // learns whether it was handed on (invite_ack), never why not: a hidden friend already looks offline to it.
    const st = this.status.get(to);
    const delivered = this.friends(a.k).has(to) && this.friends(to).has(a.k) && !!st && !st.hidden && this.byKey.has(to);
    if (delivered) this.sendKey(to, { type: "invite", from: a.k, blob: b64uEncode(f.blob) });
    send(ws, { type: "invite_ack", delivered });
  }

  deleteRow(id) {
    const r = this.rows.get(id);
    if (!r) return;
    this.rows.delete(id);
    if (this.rowByHost.get(r.host) === id) this.rowByHost.delete(r.host);
    const ws = this.bySid.get(r.sid);
    if (ws) {
      try {
        const a = ws.deserializeAttachment();
        if (a && a.row && a.row.row_id === id) {
          delete a.row;
          ws.serializeAttachment(a);
        }
      } catch {
        // the socket is closing: nothing to keep
      }
    }
  }

  async on_lobby_set(ws, a, f, now) {
    const row = f.row;
    const e = (code, field) => send(ws, { type: "error", code, ...(field ? { field } : {}), ref: "lobby_set" });
    if (row.players > row.max) return e("bad_field", "players");
    if (row.pw !== !!row.salt) return e("bad_field", "salt");
    const p = this.pub(a.k);
    if (!p) return e("not_registered");
    const good = await verifySig(b64uExact(p.sign_pub, 65), row.sess_sig, lobbySessMessage(row.row_id, row.sess_pub));
    await this.held();
    // The socket closed during the check: no row (it would stay listed with no host until the Hub loses memory).
    if (!this.live(a)) return;
    if (!good) return e("bad_field", "sess_sig");
    a = ws.deserializeAttachment() ?? a; // frames handled during the check may have changed it
    const id = b64uEncode(row.row_id);
    const taken = this.rows.get(id);
    if (taken && taken.host !== a.k) return e("row_taken");
    const old = this.rowByHost.get(a.k);
    const replacing = old !== undefined;
    const since = (replacing ? this.rows.get(old)?.pub.since : undefined) ?? now;
    if (!replacing) {
      if (this.rows.size >= L.LOBBY_ROWS) return e("lobby_full");
      const ip = this.wsIp.get(a.s);
      if (ip !== undefined) {
        let n = 0;
        for (const r of this.rows.values()) if (r.ip === ip) n++;
        if (n >= L.LOBBY_PER_IP) return e("lobby_ip_limit");
      }
    } else if (old !== id) this.deleteRow(old);
    const pub = {
      row_id: id,
      host: a.k,
      sign_pub: p.sign_pub,
      tail: p.code.slice(12),
      route: row.route,
      pw: row.pw,
      ...(row.pw ? { salt: b64uEncode(row.salt) } : {}),
      players: row.players,
      max: row.max,
      build: row.build,
      mods: cleanLabel(row.mods, 32),
      ...(row.name ? { name: row.name } : {}),
      rand: row.rand,
      rules: row.rules,
      area: row.area,
      phase: row.phase,
      ng: row.ng,
      sess_pub: b64uEncode(row.sess_pub),
      sess_sig: b64uEncode(row.sess_sig),
      since,
    };
    this.rows.set(id, { host: a.k, sid: a.s, ip: this.wsIp.get(a.s), pub });
    this.rowByHost.set(a.k, id);
    a.row = pub; // survives the Hub's idle shutdown with the socket (constructor)
    ws.serializeAttachment(a);
    send(ws, { type: "lobby_ok", row_id: id });
  }

  on_lobby_clear(ws, a) {
    const id = this.rowByHost.get(a.k);
    if (id !== undefined) this.deleteRow(id);
    send(ws, { type: "lobby_ok", row_id: null });
  }

  purgeAsks() {
    const now = this.now();
    for (const [id, q] of this.asks) {
      if (q.exp > now) continue;
      this.asks.delete(id);
      this.sendSid(q.guestSid, { type: "ask_end", ask: id, code: "expired" });
      this.sendSid(q.hostSid, { type: "ask_end", ask: id, code: "expired" });
    }
    if (this.windows.map.size > 50_000) this.windows.purge(now, DAY);
  }

  on_ask(ws, a, f, now) {
    this.purgeAsks();
    const id = b64uEncode(f.ask);
    const end = (code) => send(ws, { type: "ask_end", ask: id, code });
    const row = this.rows.get(b64uEncode(f.row));
    if (!row) return end("no_row");
    if (row.host === a.k) return end("own_row");
    if (this.asks.has(id)) return end("ask_taken");
    const ip = this.wsIp.get(a.s) ?? `?${a.s}`;
    const src = this.wsSrc.get(a.s) ?? ip;
    const g = this.windows.count(`ag:${a.k}`, now, HOUR);
    const i = this.windows.count(`ai:${ip}`, now, HOUR);
    const h = this.windows.count(`ah:${row.host}`, now, HOUR);
    // one source's share of this host's asks, whatever identities it uses
    const hs = this.windows.count(`as:${row.host}:${src}`, now, HOUR);
    if (g >= L.ASKS_PER_GUEST_HOUR || i >= L.ASKS_PER_IP_HOUR || h >= L.ASKS_PER_HOST_HOUR || hs >= L.ASKS_PER_SRC_HOST_HOUR) {
      return end("ask_limit");
    }
    this.windows.add(`ag:${a.k}`, now);
    this.windows.add(`ai:${ip}`, now);
    this.windows.add(`ah:${row.host}`, now);
    this.windows.add(`as:${row.host}:${src}`, now);
    this.asks.set(id, { guest: a.k, guestSid: a.s, host: row.host, hostSid: row.sid, row: row.pub.row_id, exp: now + L.ASK_TTL_MS });
    const p = this.pub(a.k);
    this.sendSid(row.sid, { type: "ask", ask: id, row: row.pub.row_id, from: a.k, sign_pub: p?.sign_pub ?? null, blob: b64uEncode(f.blob) });
  }

  on_ask_msg(ws, a, f, now) {
    const id = b64uEncode(f.ask);
    const q = this.asks.get(id);
    if (!q || q.guest !== a.k || q.exp <= now) return send(ws, { type: "ask_end", ask: id, code: "no_ask" });
    // Gate attempts: every guest message after the opening one, per guest and party, and per source and party (so a
    // few identities on one address cannot make the host's launcher close its gate for everyone), per hour.
    const src = this.wsSrc.get(a.s) ?? this.wsIp.get(a.s) ?? `?${a.s}`;
    const gk = `gm:${a.k}:${q.host}`;
    const sk = `gs:${src}:${q.host}`;
    if (
      this.windows.count(gk, now, HOUR) >= L.GATE_MSGS_PER_GUEST_PARTY_HOUR ||
      this.windows.count(sk, now, HOUR) >= L.GATE_MSGS_PER_SRC_PARTY_HOUR
    ) {
      this.asks.delete(id);
      this.sendSid(q.hostSid, { type: "ask_end", ask: id, code: "gate_limit" });
      return send(ws, { type: "ask_end", ask: id, code: "gate_limit" });
    }
    this.windows.add(gk, now);
    this.windows.add(sk, now);
    this.sendSid(q.hostSid, { type: "ask_msg", ask: id, blob: b64uEncode(f.blob) });
  }

  on_ask_reply(ws, a, f, now) {
    const id = b64uEncode(f.ask);
    const q = this.asks.get(id);
    if (!q || q.host !== a.k || q.exp <= now) return send(ws, { type: "ask_end", ask: id, code: "no_ask" });
    this.sendSid(q.guestSid, { type: "ask_reply", ask: id, blob: b64uEncode(f.blob), end: !!f.end });
    if (f.end) this.asks.delete(id);
  }

  on_ask_end(ws, a, f) {
    const id = b64uEncode(f.ask);
    const q = this.asks.get(id);
    if (!q || (q.host !== a.k && q.guest !== a.k)) return;
    this.asks.delete(id);
    this.sendSid(q.host === a.k ? q.guestSid : q.hostSid, { type: "ask_end", ask: id, code: "closed" });
  }

  // ---------------- dev and test hooks ----------------

  devCounters() {
    return { ...this.dev, stat_writes: this.players.writes, stat_rows: this.players.rows, sockets: this.ctx.getWebSockets().length, identities_online: this.byKey.size, rows: this.rows.size, nonces: this.nonces.size };
  }

  testHook(op, arg) {
    if (this.env.NW_TEST !== "1") throw new Error("test hooks off");
    if (op === "clock") this.clock = arg;
    else if (op === "sweep") this.sweep();
    // An open call keeps the object from hibernating (and losing its memory) until "unpin" (test/helpers.js oneHubLife).
    else if (op === "pin") return this.unpin ? false : new Promise((r) => (this.unpin = r));
    else if (op === "pinned") return !!this.unpin;
    else if (op === "unpin") {
      this.unpin?.(true);
      this.unpin = null;
    }
    else if (op === "state")
      return { sockets: this.ctx.getWebSockets().length, keys: this.byKey.size, rows: this.rows.size, asks: this.asks.size, statuses: this.status.size, nonces: this.nonces.size };
    else if (op === "nonceCap") this.nonceCap = arg ?? L.NONCE_CAP;
    else if (op === "hold") this.hold = arg ?? 0;
    else if (op === "sql") return this.sql.exec(arg).toArray();
    else if (op === "regCount") this.regDay = arg === null ? null : { day: day(this.now()), n: arg };
    else if (op === "powBase") this.powBase = arg ?? workBase(this.env);
    return null;
  }
}
