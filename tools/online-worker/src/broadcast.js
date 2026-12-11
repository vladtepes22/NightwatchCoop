// Owner broadcasts (PROTOCOL.md 12): a short text the project's owner signs on their own PC (Ed25519,
// scripts/broadcast.mjs) and every launcher with online features shows. The Worker only stores and forwards it: the
// owner's private key never reaches it, and launchers check the signature against the public key pinned in their source,
// so neither the Worker nor its account can put words in front of the players. The Worker checks the same signature too,
// so a stolen admin token alone cannot broadcast either.

import { b64uEncode, b64uExact, concat, u16be, u64be, utf8 } from "./bytes.js";
import { T, Invalid, checkObject, depthOk } from "./validate.js";

// The owner's broadcast public key: b64u of the 32-byte Ed25519 key that `npm run broadcast-keygen` prints. PLACEHOLDER
// until the owner replaces it: while it does not decode to 32 bytes the admin route answers 404 and nothing is ever sent.
// The launcher pins the same key (launcher Core/Online/Broadcasts.cs, PinnedPublicKey).
export const BROADCAST_PUB = "PLACEHOLDER: paste the key printed by npm run broadcast-keygen";

export const MAX_CHARS = 280; // Unicode code points
export const MAX_LINES = 3;
export const MAX_LIFE_MS = 14 * 86_400_000;
export const AHEAD_MS = 10 * 60_000; // issued_ms at most this far ahead of the Worker's clock
export const TOKEN_MIN = 32; // a shorter BROADCAST_TOKEN counts as not set
export const LEVELS = { info: 1, warning: 2 };
const LABEL = utf8("nw-broadcast-v1");

// Refused anywhere in the text: C0 controls but LF, DEL and C1 controls, line / paragraph separators, format characters
// (bidi overrides, zero-width), private use, lone surrogates (a launcher's strict JSON reader refuses those outright).
const BAD_CHAR = /[\u0000-\u0009\u000b-\u001f\u007f-\u009f\u2028\u2029\p{Cf}\p{Co}\p{Cs}]/u;

// PROTOCOL 12 text rules: plain text, 1-280 code points, at most 3 lines (LF only), something besides spaces and LFs.
export function textOk(text) {
  if (typeof text !== "string" || text.length > 2 * MAX_CHARS || BAD_CHAR.test(text)) return false;
  if ([...text].length > MAX_CHARS || text.split("\n").length > MAX_LINES) return false;
  return /[^ \n]/.test(text);
}

// The signed bytes: "nw-broadcast-v1" || id(16) || u64be(issued_ms) || u64be(expires_ms) || u8(level) || u16be(n) || text.
export function signedBytes(id, text, issuedMs, expiresMs, level) {
  const t = utf8(text);
  return concat(LABEL, id, u64be(issuedMs), u64be(expiresMs), new Uint8Array([LEVELS[level]]), u16be(t.length), t);
}

export async function verify(pub, sig, message) {
  try {
    const key = await crypto.subtle.importKey("raw", pub, { name: "Ed25519" }, false, ["verify"]);
    return await crypto.subtle.verify({ name: "Ed25519" }, key, sig, message);
  } catch {
    return false;
  }
}

// The pinned key, or null (placeholder: the feature is off). Tests (NW_TEST=1 only, never in production) bring their own.
export function pinnedKey(env) {
  const text = env.NW_TEST === "1" && typeof env.NW_BROADCAST_TEST_PUB === "string" ? env.NW_BROADCAST_TEST_PUB : BROADCAST_PUB;
  return b64uExact(text, 32);
}

// Authorization: Bearer <BROADCAST_TOKEN> (Worker secret, 32+ characters), compared as SHA-256 in constant time (the
// length stays hidden too). False also while the token or the pinned key is missing: the route then reads as unknown.
export async function authorized(request, env) {
  const secret = env.BROADCAST_TOKEN;
  if (typeof secret !== "string" || secret.length < TOKEN_MIN || !pinnedKey(env)) return false;
  const m = /^Bearer ([\x21-\x7e]{1,512})$/.exec(request.headers.get("authorization") || "");
  if (!m) return false;
  const [a, b] = await Promise.all([crypto.subtle.digest("SHA-256", utf8(m[1])), crypto.subtle.digest("SHA-256", utf8(secret))]);
  return crypto.subtle.timingSafeEqual(a, b);
}

const text = (v, f) => {
  if (!textOk(v)) throw new Invalid("bad_field", f);
  return v;
};
const ms = T.int(1, 2 ** 53 - 1);
const MSG = { id: T.bytes(16), text, issued_ms: ms, expires_ms: ms, level: T.oneOf(Object.keys(LEVELS)), sig: T.bytes(64) };

// The body of POST /v1/admin/broadcast: empty or {"clear": true} -> {msg: null}; else a signed broadcast that is well
// formed, within its lifetime and signed by the pinned key -> {msg} in its wire form. Throws Invalid otherwise.
export async function parseBody(raw, env, now) {
  if (raw.length === 0) return { msg: null };
  let v;
  try {
    v = JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(raw));
  } catch {
    throw new Invalid("bad_json");
  }
  if (v === null || typeof v !== "object" || Array.isArray(v)) throw new Invalid("bad_json");
  if (!depthOk(v)) throw new Invalid("too_deep");
  if (Object.hasOwn(v, "clear")) {
    const c = checkObject({ clear: T.bool() }, v);
    if (!c.clear) throw new Invalid("bad_field", "clear");
    return { msg: null };
  }
  const b = checkObject(MSG, v);
  if (b.expires_ms <= b.issued_ms || b.expires_ms - b.issued_ms > MAX_LIFE_MS) throw new Invalid("bad_field", "expires_ms");
  if (b.issued_ms > now + AHEAD_MS) throw new Invalid("bad_field", "issued_ms");
  if (b.expires_ms <= now) throw new Invalid("expired");
  if (!(await verify(pinnedKey(env), b.sig, signedBytes(b.id, b.text, b.issued_ms, b.expires_ms, b.level)))) {
    throw new Invalid("bad_field", "sig");
  }
  return {
    msg: { id: b64uEncode(b.id), text: b.text, issued_ms: b.issued_ms, expires_ms: b.expires_ms, level: b.level, sig: b64uEncode(b.sig) },
  };
}

// The Hub's copy: one row in SQLite (survives hibernation, eviction and a deploy), read once per object life, dropped
// lazily once expired (no alarm: nothing wakes the object for it).
const SCHEMA = "CREATE TABLE IF NOT EXISTS broadcast (one INTEGER PRIMARY KEY CHECK (one = 1), msg TEXT NOT NULL, expires_ms INTEGER NOT NULL)";

export class BroadcastStore {
  constructor(sql) {
    this.sql = sql;
    this.sql.exec(SCHEMA);
    this.cached = undefined; // undefined: not read yet; null: none
  }

  // The current broadcast in wire form, or null.
  current(now) {
    if (this.cached === undefined) {
      const row = this.sql.exec("SELECT msg FROM broadcast WHERE one = 1").toArray()[0];
      this.cached = row ? JSON.parse(row.msg) : null;
    }
    if (this.cached && this.cached.expires_ms <= now) this.set(null);
    return this.cached;
  }

  // Stores (msg) or clears (null).
  set(msg) {
    if (msg) this.sql.exec("INSERT OR REPLACE INTO broadcast (one, msg, expires_ms) VALUES (1, ?, ?)", JSON.stringify(msg), msg.expires_ms);
    else this.sql.exec("DELETE FROM broadcast");
    this.cached = msg;
  }
}
