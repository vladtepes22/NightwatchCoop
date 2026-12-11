// Player statistics of the Hub (PROTOCOL.md 2.3 stats, 7): unique players per UTC day and per ISO week without a
// per-player row and without a stored key. A "player" is an identity whose presence socket authenticated.
//
// Each open period (the current day, the current week) is a HyperLogLog sketch: 16,384 one-byte registers in one row
// of `period_sketch`. A player sets register idx to max(register, rank), where idx and rank come from
// HMAC-SHA256(period key, key id) and the period key is HMAC-SHA256(Worker secret STATS_SALT_KEY, "nw-stats-v1|" ||
// period): derived in memory, never stored. When the period ends (checked on the next socket event or stats read, no
// timers) only its estimate goes into the totals and its sketch row is deleted. Without the secret STATS_SALT_KEY
// (at least 32 characters) no player is counted and GET /v1/stats is off.
//
// Trade-off against the earlier salted-hash rows: a count is an estimate (standard error ~0.8 %; with few players
// usually exact), and storage holds no row per player. A reader of the storage alone learns only the counts; a reader
// who also has the secret can test a known key id against a sketch it can read (the open periods, and closed ones for
// 30 days through point-in-time recovery) and learn "certainly not counted" or "maybe counted" (at 1000 players about
// 6 % of the registers are set, so the test is not proof).

import { b64uExact } from "./bytes.js";
import { utf8 } from "./bytes.js";
import * as L from "./limits.js";

const DAY = 86_400_000;
const P = 14;
const M = 1 << P;
const ALPHA = 0.7213 / (1 + 1.079 / M);

export const STATS_SCHEMA = `
DROP TABLE IF EXISTS period_salts;
DROP TABLE IF EXISTS period_seen;
CREATE TABLE IF NOT EXISTS period_sketch (period TEXT PRIMARY KEY, regs BLOB NOT NULL) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS daystats (day TEXT PRIMARY KEY, players INTEGER NOT NULL DEFAULT 0,
  peak_online INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS weekstats (week TEXT PRIMARY KEY, players INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS stats_meta (k TEXT PRIMARY KEY, v INTEGER NOT NULL);
`;

export const isoDay = (ms) => new Date(ms).toISOString().slice(0, 10);

// ISO 8601 week of a UTC time, "YYYY-Www" (weeks start on Monday; week 1 holds the year's first Thursday).
export function isoWeek(ms) {
  const dayStart = Math.floor(ms / DAY) * DAY;
  const weekday = (new Date(dayStart).getUTCDay() + 6) % 7; // Monday 0
  const thursday = dayStart + (3 - weekday) * DAY;
  const year = new Date(thursday).getUTCFullYear();
  const jan1 = Date.UTC(year, 0, 1);
  const week = 1 + Math.floor((thursday - jan1) / (7 * DAY));
  return `${year}-W${String(week).padStart(2, "0")}`;
}

const dayPeriod = (ms) => `d:${isoDay(ms)}`;
const weekPeriod = (ms) => `w:${isoWeek(ms)}`;

export const statsSecretOk = (s) => typeof s === "string" && s.length >= L.STATS_SALT_KEY_MIN;

// Register and rank of a 32-byte HMAC: the first 14 bits pick the register; the rank is 1 + the leading zero bits of
// the next 64 bits (bytes 4-11).
export function hllPos(mac) {
  const b = new Uint8Array(mac);
  const idx = ((b[0] << 8) | b[1]) >> (16 - P);
  let zeros = 0;
  for (let i = 4; i < 12; i++) {
    if (b[i] === 0) {
      zeros += 8;
      continue;
    }
    zeros += Math.clz32(b[i]) - 24;
    break;
  }
  return { idx, rank: zeros + 1 };
}

// HyperLogLog estimate with the small-range (linear counting) correction; 64-bit ranks need no large-range one.
export function hllEstimate(regs) {
  let sum = 0;
  let empty = 0;
  for (let i = 0; i < M; i++) {
    sum += 2 ** -regs[i];
    if (regs[i] === 0) empty++;
  }
  if (empty === M) return 0;
  const e = (ALPHA * M * M) / sum;
  if (e <= 2.5 * M && empty > 0) return Math.round(M * Math.log(M / empty));
  return Math.round(e);
}

export class PlayerStats {
  // now(): the Hub's clock; byKey(): the Hub's map of key ids with an authenticated presence socket (each once);
  // secret: the Worker secret STATS_SALT_KEY (players are not counted without it).
  constructor(ctx, sql, now, byKey, secret) {
    this.ctx = ctx;
    this.sql = sql;
    this.now = now;
    this.byKey = byKey;
    this.secret = statsSecretOk(secret) ? secret : null;
    this.root = null; // Promise<CryptoKey> of the secret
    this.dayNo = null; // UTC day the periods were last checked for (memory)
    this.keys = new Map(); // period -> Promise<CryptoKey> (memory only)
    this.sketches = new Map(); // period -> Uint8Array(M) (memory copy of the row)
    this.counted = new Map(); // key id -> day period it was counted for (memory: skips repeat work)
    this.peak = null; // { day, n }
    this.writes = 0; // sketch write statements (dev counter)
    this.rows = 0; // rows they wrote (dev counter)
  }

  online() {
    return this.byKey().size;
  }

  // Runs on every socket open, frame and stats read; costs a number compare unless the UTC day changed (or the
  // object restarted). A changed day closes the ended periods and counts the identities still online for the new
  // day and week (a player online across midnight plays on both days). Returns true when the day changed.
  async tick() {
    const now = this.now();
    const dn = Math.floor(now / DAY);
    if (dn === this.dayNo) return false;
    const known = this.dayNo ?? this.sql.exec("SELECT v FROM stats_meta WHERE k = 'day'").toArray()[0]?.v;
    this.dayNo = dn;
    if (known === dn) return false; // a restart within the same day: nothing ended
    this.close(now, dn);
    this.counted.clear();
    this.notePeak(now);
    for (const key of [...this.byKey().keys()]) await this.count(key, now);
    return true;
  }

  // Every period that is not the current day or week: its estimate into the totals, then its sketch is deleted.
  close(now, dn) {
    const open = new Set([dayPeriod(now), weekPeriod(now)]);
    const ended = this.sql
      .exec("SELECT period FROM period_sketch")
      .toArray()
      .map((r) => r.period)
      .filter((p) => !open.has(p));
    this.ctx.storage.transactionSync(() => {
      for (const p of ended) {
        const n = hllEstimate(this.sketch(p));
        if (p.startsWith("d:")) {
          this.sql.exec(
            "INSERT INTO daystats (day, players) VALUES (?, ?) ON CONFLICT (day) DO UPDATE SET players = excluded.players",
            p.slice(2), n,
          );
        } else {
          this.sql.exec(
            "INSERT INTO weekstats (week, players) VALUES (?, ?) ON CONFLICT (week) DO UPDATE SET players = excluded.players",
            p.slice(2), n,
          );
        }
        this.sql.exec("DELETE FROM period_sketch WHERE period = ?", p);
      }
      this.sql.exec("INSERT INTO stats_meta (k, v) VALUES ('day', ?) ON CONFLICT (k) DO UPDATE SET v = excluded.v", dn);
    });
    for (const p of ended) {
      this.sketches.delete(p);
      this.keys.delete(p);
    }
  }

  // The period's registers (from its row, or empty; the row is written at the first change).
  sketch(period) {
    let s = this.sketches.get(period);
    if (!s) {
      const row = this.sql.exec("SELECT regs FROM period_sketch WHERE period = ?", period).toArray()[0];
      s = new Uint8Array(M);
      if (row && row.regs && row.regs.byteLength === M) s.set(new Uint8Array(row.regs));
      this.sketches.set(period, s);
    }
    return s;
  }

  // The period's HMAC key, derived from the secret in memory.
  periodKey(period) {
    let k = this.keys.get(period);
    if (!k) {
      this.root ??= crypto.subtle.importKey("raw", utf8(this.secret), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
      k = this.root
        .then((root) => crypto.subtle.sign("HMAC", root, utf8(`nw-stats-v1|${period}`)))
        .then((raw) => crypto.subtle.importKey("raw", raw, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]));
      this.keys.set(period, k);
    }
    return k;
  }

  // One authenticated identity: into the current day's and week's sketches. A key already counted today (memory) costs
  // nothing; otherwise two HMACs and, when a register rises, one statement writing the changed sketch rows.
  async count(key, now) {
    if (!this.secret) return;
    const d = dayPeriod(now);
    const w = weekPeriod(now);
    if (this.counted.get(key) === d) return;
    if (this.counted.size >= 100_000) this.counted.clear();
    this.counted.set(key, d);
    const id = b64uExact(key, 16);
    if (!id) return;
    const [kd, kw] = await Promise.all([this.periodKey(d), this.periodKey(w)]);
    const [hd, hw] = await Promise.all([crypto.subtle.sign("HMAC", kd, id), crypto.subtle.sign("HMAC", kw, id)]);
    // The day ended while hashing: the closing tick counts the identities still online for the new day instead.
    if (dayPeriod(this.now()) !== d) return;
    const changed = [];
    for (const [p, mac] of [
      [d, hd],
      [w, hw],
    ]) {
      const s = this.sketch(p);
      const { idx, rank } = hllPos(mac);
      if (rank > s[idx]) {
        s[idx] = rank;
        changed.push(p);
      }
    }
    if (!changed.length) return;
    const sqlText = `INSERT INTO period_sketch (period, regs) VALUES ${changed.map(() => "(?, ?)").join(", ")}
      ON CONFLICT (period) DO UPDATE SET regs = excluded.regs`;
    const args = changed.flatMap((p) => [p, this.sketch(p)]);
    const c = this.sql.exec(sqlText, ...args);
    this.writes++;
    this.rows += c.rowsWritten;
  }

  // The day's highest number of identities online at once: one write each time it rises.
  notePeak(now) {
    const day = isoDay(now);
    if (!this.peak || this.peak.day !== day) {
      const r = this.sql.exec("SELECT peak_online FROM daystats WHERE day = ?", day).toArray()[0];
      this.peak = { day, n: r ? r.peak_online : 0 };
    }
    const n = this.online();
    if (n <= this.peak.n) return;
    this.peak.n = n;
    this.sql.exec(
      "INSERT INTO daystats (day, peak_online) VALUES (?, ?) ON CONFLICT (day) DO UPDATE SET peak_online = excluded.peak_online",
      day, n,
    );
  }

  // The GET /v1/stats answer (call tick() first).
  report() {
    const now = this.now();
    const online = this.online();
    const today = isoDay(now);
    const thisWeek = isoWeek(now);
    const dayPlayers = hllEstimate(this.sketch(`d:${today}`));
    const weekPlayers = hllEstimate(this.sketch(`w:${thisWeek}`));

    const from = isoDay(now - (L.STATS_DAYS - 1) * DAY);
    const dayRows = new Map();
    for (const r of this.sql.exec("SELECT day, players, peak_online FROM daystats WHERE day >= ?", from)) dayRows.set(r.day, r);
    const joins = new Map();
    for (const r of this.sql.exec("SELECT day, outcome, n FROM joinstats WHERE day >= ?", from)) {
      let j = joins.get(r.day);
      if (!j) joins.set(r.day, (j = {}));
      j[r.outcome] = r.n;
    }
    const todayPeak = Math.max(dayRows.get(today)?.peak_online ?? 0, online);
    const days = [];
    for (let i = L.STATS_DAYS - 1; i >= 0; i--) {
      const day = isoDay(now - i * DAY);
      const r = dayRows.get(day);
      days.push({
        day,
        players: day === today ? dayPlayers : r?.players ?? 0,
        peak_online: day === today ? todayPeak : r?.peak_online ?? 0,
        joins: Object.fromEntries(L.STATS_OUTCOMES.map((o) => [o, joins.get(day)?.[o] ?? 0])),
      });
    }

    const firstWeek = isoWeek(now - (L.STATS_WEEKS - 1) * 7 * DAY);
    const weekRows = new Map();
    for (const r of this.sql.exec("SELECT week, players FROM weekstats WHERE week >= ?", firstWeek)) weekRows.set(r.week, r.players);
    const weeks = [];
    for (let i = L.STATS_WEEKS - 1; i >= 0; i--) {
      const week = isoWeek(now - i * 7 * DAY);
      weeks.push({ week, players: week === thisWeek ? weekPlayers : weekRows.get(week) ?? 0 });
    }

    // All-time highs over the closed totals and the running values; on a tie the later period wins.
    const best = (sqlText, current, arg) => {
      const r = this.sql.exec(sqlText, arg).toArray()[0];
      return r && r.v > current ? r : null;
    };
    const md = best("SELECT day AS p, players AS v FROM daystats WHERE day <> ? ORDER BY players DESC, day DESC LIMIT 1", dayPlayers, today);
    const mw = best("SELECT week AS p, players AS v FROM weekstats WHERE week <> ? ORDER BY players DESC, week DESC LIMIT 1", weekPlayers, thisWeek);
    const mo = best("SELECT day AS p, peak_online AS v FROM daystats WHERE day <> ? ORDER BY peak_online DESC, day DESC LIMIT 1", todayPeak, today);
    return {
      server_ms: now,
      online_now: online,
      max_online: mo ? { day: mo.p, online: mo.v } : { day: today, online: todayPeak },
      max_daily_players: md ? { day: md.p, players: md.v } : { day: today, players: dayPlayers },
      max_weekly_players: mw ? { week: mw.p, players: mw.v } : { week: thisWeek, players: weekPlayers },
      days,
      weeks,
    };
  }
}
