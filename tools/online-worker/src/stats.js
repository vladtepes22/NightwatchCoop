// Player statistics of the Hub (PROTOCOL.md 2.3 stats, 7): unique players per UTC day and per ISO week without
// keeping who played. A "player" is an identity whose presence socket authenticated. Each open period (the current
// day, the current week) has its own random salt; a player is the row HMAC-SHA256(salt, key id)[0..16] in that
// period's set. When the period ends (checked on the next socket event or stats read, no timers) only the count goes
// into the totals and the period's hashes and salt are deleted. Totals hold counts only: no ids, addresses or names.

import { b64uEncode, b64uExact, randomBytes } from "./bytes.js";
import * as L from "./limits.js";

const DAY = 86_400_000;

export const STATS_SCHEMA = `
CREATE TABLE IF NOT EXISTS period_salts (period TEXT PRIMARY KEY, salt TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS period_seen (period TEXT NOT NULL, h TEXT NOT NULL, PRIMARY KEY (period, h)) WITHOUT ROWID;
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

export class PlayerStats {
  // now(): the Hub's clock; byKey(): the Hub's map of key ids with an authenticated presence socket (each once).
  constructor(ctx, sql, now, byKey) {
    this.ctx = ctx;
    this.sql = sql;
    this.now = now;
    this.byKey = byKey;
    this.dayNo = null; // UTC day the periods were last checked for (memory)
    this.salts = new Map(); // period -> Promise<CryptoKey>
    this.counted = new Map(); // key id -> day period it was counted for (memory: skips repeat writes)
    this.peak = null; // { day, n }
    this.inserts = 0; // insert statements into the sets (dev counter)
    this.rows = 0; // rows they wrote (dev counter)
  }

  online() {
    return this.byKey().size;
  }

  // Runs on every socket open, frame and stats read; costs a number compare unless the UTC day changed (or the
  // object restarted). A changed day closes the ended periods and counts the identities still online for the new
  // day and week (a player online across midnight plays on both days).
  async tick() {
    const now = this.now();
    const dn = Math.floor(now / DAY);
    if (dn === this.dayNo) return;
    const known = this.dayNo ?? this.sql.exec("SELECT v FROM stats_meta WHERE k = 'day'").toArray()[0]?.v;
    this.dayNo = dn;
    if (known === dn) return; // a restart within the same day: nothing ended
    this.close(now, dn);
    this.counted.clear();
    this.notePeak(now);
    for (const key of [...this.byKey().keys()]) await this.count(key, now);
  }

  // Every period that is not the current day or week: count into the totals, then delete its hashes and its salt.
  close(now, dn) {
    const open = new Set([dayPeriod(now), weekPeriod(now)]);
    const ended = this.sql
      .exec("SELECT period FROM period_salts")
      .toArray()
      .map((r) => r.period)
      .filter((p) => !open.has(p));
    this.ctx.storage.transactionSync(() => {
      for (const p of ended) {
        const n = this.sql.exec("SELECT COUNT(*) AS n FROM period_seen WHERE period = ?", p).one().n;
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
        this.sql.exec("DELETE FROM period_seen WHERE period = ?", p);
        this.sql.exec("DELETE FROM period_salts WHERE period = ?", p);
      }
      this.sql.exec("INSERT INTO stats_meta (k, v) VALUES ('day', ?) ON CONFLICT (k) DO UPDATE SET v = excluded.v", dn);
    });
    for (const p of ended) this.salts.delete(p);
  }

  // The period's HMAC key; its random salt is made (and stored for the period only) at the period's first player.
  salt(period) {
    let k = this.salts.get(period);
    if (!k) {
      const row = this.sql.exec("SELECT salt FROM period_salts WHERE period = ?", period).toArray()[0];
      let raw = row ? b64uExact(row.salt, 32) : null;
      if (!raw) {
        raw = randomBytes(32);
        this.sql.exec("INSERT OR REPLACE INTO period_salts (period, salt) VALUES (?, ?)", period, b64uEncode(raw));
      }
      k = crypto.subtle.importKey("raw", raw, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
      this.salts.set(period, k);
    }
    return k;
  }

  // One authenticated identity: into the current day's and week's sets. A key already counted today (memory) costs
  // nothing; otherwise one statement, which writes a day row once per player-day and a week row once per player-week.
  async count(key, now) {
    const d = dayPeriod(now);
    const w = weekPeriod(now);
    if (this.counted.get(key) === d) return;
    if (this.counted.size >= 100_000) this.counted.clear();
    this.counted.set(key, d);
    const id = b64uExact(key, 16);
    if (!id) return;
    const [kd, kw] = await Promise.all([this.salt(d), this.salt(w)]);
    const [hd, hw] = await Promise.all([crypto.subtle.sign("HMAC", kd, id), crypto.subtle.sign("HMAC", kw, id)]);
    // The day ended while hashing: the closing tick counts the identities still online for the new day instead.
    if (dayPeriod(this.now()) !== d || !this.salts.has(d)) return;
    const c = this.sql.exec(
      "INSERT OR IGNORE INTO period_seen (period, h) VALUES (?, ?), (?, ?)",
      d, b64uEncode(new Uint8Array(hd, 0, 16)), w, b64uEncode(new Uint8Array(hw, 0, 16)),
    );
    this.inserts++;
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
    const running = (p) => this.sql.exec("SELECT COUNT(*) AS n FROM period_seen WHERE period = ?", p).one().n;
    const dayPlayers = running(`d:${today}`);
    const weekPlayers = running(`w:${thisWeek}`);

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
