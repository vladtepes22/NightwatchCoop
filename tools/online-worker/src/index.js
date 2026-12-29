// The thin stateless Worker: route table, caps, schemas, rate limits and signatures before any Durable Object call.
// Logs carry route + error code only (never URLs, bodies, IPs or ids).

import { b64uEncode, b64uExact, utf8, randomBytes } from "./bytes.js";
import { keyId, verifySig, httpSigMessage, dhSigMessage, mboxOwnMessage, workBits } from "./nwcrypto.js";
import { T, opt, Invalid, parseChecked } from "./validate.js";
import * as L from "./limits.js";
import { counters, count } from "./counters.js";
import { addrKeys, isLoopback } from "./ip.js";
import { statsSecretOk } from "./stats.js";
import { workBase, workDay } from "./work.js";
import { relayConfig, relayAnswer } from "./relay.js";
import * as Broadcast from "./broadcast.js";

export { Hub } from "./hub.js";
export { Mailbox } from "./mailbox.js";

const b8 = T.bytes(8);
const b16 = T.bytes(16);
const b64 = T.bytes(64);
const b65 = T.bytes(65);
const noteBlob = T.blob(L.BLOB_MIN, L.NOTE_MAX);
const blob = T.blob(L.BLOB_MIN, L.BLOB_MAX);
const tsInt = T.int(0, 2 ** 53 - 1);

// auth: "sig" (NW-Sig + NW-Pub, 1.10), "own" (mailbox owner signature in the body, 1.9), "none".
const ROUTES = {
  "GET /v1/info": { kind: "info" },
  "POST /v1/id/register": {
    auth: "sig",
    hub: "register",
    schema: { dh_pub: b65, dh_sig: b64, pow: opt(T.object({ day: T.int(0, 2 ** 32 - 1), n: b8 })) },
  },
  "POST /v1/id/lookup": { auth: "sig", hub: "lookup", schema: { code: T.rawText(64) } },
  "POST /v1/friends/list": { auth: "sig", hub: "list", cap: L.BODY_CAP_LARGE, schema: {} },
  "POST /v1/friends/request": { auth: "sig", hub: "request", cap: L.BODY_CAP_LARGE, schema: { to: b16, note: noteBlob } },
  "POST /v1/friends/accept": { auth: "sig", hub: "accept", cap: L.BODY_CAP_LARGE, schema: { from: b16, note: noteBlob } },
  "POST /v1/friends/notes": {
    auth: "sig",
    hub: "notes",
    cap: L.BODY_CAP_LARGE,
    schema: { notes: T.list(T.object({ to: b16, note: noteBlob }), L.NOTES_PER_CALL) },
  },
  "POST /v1/friends/decline": { auth: "sig", hub: "decline", cap: L.BODY_CAP_LARGE, schema: { from: b16 } },
  "POST /v1/friends/remove": { auth: "sig", hub: "remove", cap: L.BODY_CAP_LARGE, schema: { key_id: b16 } },
  "POST /v1/friends/block": { auth: "sig", hub: "block", cap: L.BODY_CAP_LARGE, schema: { key_id: b16 } },
  "POST /v1/friends/unblock": { auth: "sig", hub: "unblock", cap: L.BODY_CAP_LARGE, schema: { key_id: b16 } },
  "GET /v1/ws/presence": { kind: "ws_hub" },
  "POST /v1/mbox/put": { auth: "none", mbox: "put", schema: { mbox: b16, to: T.target(), blob, slot: opt(b16) } },
  "POST /v1/mbox/fetch": { auth: "none", mbox: "fetchTag", schema: { mbox: b16, tag: b16 } },
  "POST /v1/mbox/hello": {
    auth: "own",
    mbox: "hello",
    schema: { mbox: b16, owner_pub: b65, ts: tsInt, nonce: b16, sig: b64, blob },
  },
  "POST /v1/mbox/take": { auth: "own", mbox: "take", schema: { mbox: b16, owner_pub: b65, ts: tsInt, nonce: b16, sig: b64 } },
  "GET /v1/ws/mbox": { kind: "ws_mbox" },
  "GET /v1/lobby": { kind: "lobby" },
  "POST /v1/stats/join": { auth: "none", hub: "statJoin", schema: { outcome: T.oneOf(L.STATS_OUTCOMES) } },
  // Relay tokens (PROTOCOL 11): the host's needs the mailbox owner's signature, a guest's only the mailbox id.
  "POST /v1/relay/host": { auth: "own", relay: "host", schema: { mbox: b16, owner_pub: b65, ts: tsInt, nonce: b16, sig: b64 } },
  "POST /v1/relay/guest": { auth: "none", relay: "guest", schema: { mbox: b16 } },
  "GET /v1/stats": { kind: "stats" }, // private: Authorization: Bearer <STATS_TOKEN>, else 404 like an unknown route
  "POST /v1/admin/broadcast": { kind: "broadcast" }, // private: Bearer <BROADCAST_TOKEN> (PROTOCOL 12), else 404 as above
  "GET /v1/dev/counters": { kind: "dev" },
};


const JSON_HEADERS = { "content-type": "application/json; charset=utf-8", "cache-control": "no-store" };

function json(status, obj, extra = {}) {
  return new Response(JSON.stringify(obj), { status, headers: { ...JSON_HEADERS, ...extra } });
}

const fail = (status, code, extra) => json(status, { error: code, ...extra });

class HttpError extends Error {
  constructor(status, code, extra) {
    super(code);
    this.status = status;
    this.code = code;
    this.extra = extra;
  }
}

// HSTS on every answer: a browser that reached the API once asks over HTTPS from then on. This host only: no
// includeSubDomains (the domain's other names are not this Worker's) and no preload (hard to take back).
const HSTS = "max-age=31536000";

// A copy: cached answers and the Durable Objects' have read-only headers. A 101 keeps its socket through the copy.
function withHsts(res) {
  const out = new Response(res.body, res);
  out.headers.set("strict-transport-security", HSTS);
  return out;
}

export default {
  async fetch(request, env, ctx) {
    return withHsts(await answer(request, env, ctx));
  },
};

async function answer(request, env, ctx) {
  const url = new URL(request.url);
  const name = `${request.method} ${url.pathname}`;
  const route = ROUTES[name];
  if (
    !route ||
    url.search ||
    (route.kind === "dev" && env.NW_DEV !== "1") ||
    (route.kind === "stats" && !(await statsAuthorized(request, env))) ||
    (route.kind === "broadcast" && !(await Broadcast.authorized(request, env)))
  ) {
    count("worker", "not_found");
    // A known path with another method is still "not found": no route list for scanners.
    return fail(404, "not_found");
  }
  count("worker", name);
  try {
    return await handle(route, name, url, request, env, ctx);
  } catch (e) {
    if (e instanceof HttpError) {
      count("outcome", `${e.status}`);
      return fail(e.status, e.code, e.extra);
    }
    if (e instanceof Invalid) {
      count("outcome", "400");
      return fail(400, e.code, e.field ? { field: e.field } : undefined);
    }
    count("outcome", "500");
    console.error(JSON.stringify({ route: name, error: "internal" }));
    return fail(500, "internal");
  }
}

// The client's address keys (src/ip.js): `rate` (IPv6 /64) for rate limits and per-address caps, `src` (IPv6 /56) for
// registrations and per-source shares.
function clientAddr(request, env) {
  let ip = null;
  if (env.NW_DEV === "1") {
    const dev = request.headers.get("nw-dev-ip");
    if (dev && dev.length <= 64) ip = dev;
  }
  const addr = ip ?? (request.headers.get("cf-connecting-ip") || "local");
  const keys = addrKeys(addr);
  if (isLoopback(addr)) keys.src = `lo:${b64uEncode(randomBytes(6))}`;
  return keys;
}

async function limit(binding, key) {
  if (!binding) return; // absent in some test setups
  const { success } = await binding.limit({ key });
  if (!success) throw new HttpError(429, "rate_limited");
}

const hubStub = (env) => env.HUB.get(env.HUB.idFromName("hub"));
const mboxStub = (env, mbox) => env.MAILBOX.get(env.MAILBOX.idFromName(b64uEncode(mbox)));

async function handle(route, name, url, request, env, ctx) {
  const { rate: ip, src } = clientAddr(request, env);
  switch (route.kind) {
    case "info":
      return json(200, { versions: L.VERSIONS, server_ms: Date.now() });
    case "dev":
      return json(200, { worker: counters.worker, outcomes: counters.outcome, do_calls: counters.do, hub: await hubStub(env).devCounters() });
    case "lobby":
      await limit(env.RL_IP, ip);
      await limit(env.RL_ANON, ip);
      return cached(L.LOBBY_CACHE_KEY, L.LOBBY_CACHE_S, ctx, async () => {
        count("do", "Hub.lobbyList");
        return hubStub(env).lobbyList();
      });
    case "stats":
      // Only after the token matched (a 429 here would tell a scanner that the route exists).
      await limit(env.RL_IP, ip);
      count("do", "Hub.stats");
      return json(200, await hubStub(env).stats());
    case "broadcast": {
      // The owner's broadcast (PROTOCOL 12): after the token matched, rate limits, then shape, lifetime and the owner's
      // signature (src/broadcast.js) before the Hub is called. An empty body or {"clear":true} clears it.
      await limit(env.RL_IP, ip);
      await limit(env.RL_KEY, "admin:broadcast");
      const raw = await readCapped(request, L.BODY_CAP);
      const ctype = (request.headers.get("content-type") || "").toLowerCase().split(";")[0].trim();
      if (raw.length > 0 && ctype !== "application/json") throw new HttpError(415, "bad_content_type");
      const { msg } = await Broadcast.parseBody(raw, env, Date.now());
      count("do", "Hub.setBroadcast");
      return json(200, await hubStub(env).setBroadcast(msg));
    }
    case "ws_hub":
    case "ws_mbox": {
      if ((request.headers.get("upgrade") || "").toLowerCase() !== "websocket") throw new HttpError(426, "upgrade_required");
      // Browsers always send Origin on a WebSocket upgrade and sockets have no CORS: refusing it keeps any web page
      // from opening sockets from its visitors' browsers (and getting their addresses banned). The launcher's
      // ClientWebSocket sends no Origin.
      if (request.headers.has("origin")) throw new HttpError(403, "origin_refused");
      await limit(env.RL_IP, ip);
      await limit(env.RL_ANON, ip);
      const headers = { upgrade: "websocket", "nw-ip": ip, "nw-src": src };
      for (const h of ["sec-websocket-key", "sec-websocket-version", "sec-websocket-extensions"]) {
        const v = request.headers.get(h);
        if (v) headers[h] = v;
      }
      if (route.kind === "ws_hub") {
        count("do", "Hub.fetch");
        return hubStub(env).fetch(new Request("https://hub.internal/ws", { headers }));
      }
      const mbox = b64uExact(request.headers.get("nw-mbox") || "", 16);
      if (!mbox) throw new Invalid("bad_field", "NW-Mbox");
      headers["nw-mbox"] = b64uEncode(mbox);
      count("do", "Mailbox.fetch");
      return mboxStub(env, mbox).fetch(new Request("https://mbox.internal/ws", { headers }));
    }
  }

  // POST routes with a JSON body.
  await limit(env.RL_IP, ip);
  if (route.auth !== "sig") await limit(env.RL_ANON, ip);
  const ctype = (request.headers.get("content-type") || "").toLowerCase().split(";")[0].trim();
  if (ctype !== "application/json") throw new HttpError(415, "bad_content_type");
  const raw = await readCapped(request, route.cap ?? L.BODY_CAP);
  let text;
  try {
    text = new TextDecoder("utf-8", { fatal: true }).decode(raw);
  } catch {
    throw new Invalid("bad_json");
  }
  const body = parseChecked(text, route.schema);
  // Join statistics: one global budget for all clients (per location), so many /64s cannot flood the Hub through
  // this anonymous route. Legitimate volume is ~2 a player-day. Off under `wrangler dev` (load tests).
  if (route.hub === "statJoin" && env.NW_DEV !== "1") await limit(env.RL_GLOBAL, L.STATS_JOIN_GLOBAL_KEY);
  // Relay tokens: "no relay" until the Worker's relay variables are set, before any signature check or object call.
  const relay = route.relay ? await relayConfig(env) : null;
  if (route.relay && !relay) return json(200, { relay: null });

  if (route.auth === "sig") {
    const parts = sigParts(request);
    // Registration work (1.13): one hash, before the signature checks. The Hub decides whether it is enough and for
    // the right day; work under the floor never gets that far.
    let pow = null;
    if (route.hub === "register" && body.pow) {
      const floor = workBase(env);
      pow = { day: body.pow.day, bits: await workBits(parts.kid, body.pow.day, body.pow.n) };
      if (pow.bits < floor) throw new HttpError(428, "pow_required", { pow: { bits: floor, day: workDay(Date.now()) } });
    }
    const who = await verifyHttpSig(request, url.pathname, raw, parts);
    await limit(env.RL_KEY, who.keyB64);
    if (route.hub === "register" && !(await verifySig(who.signPub, body.dh_sig, dhSigMessage(body.dh_pub)))) {
      throw new HttpError(400, "bad_dh_sig");
    }
    count("do", `Hub.${route.hub}`);
    const r = await hubStub(env)[route.hub]({ ...who, ip, src, body, pow });
    return json(r.status, r.body);
  }
  if (route.auth === "own") {
    const now = Date.now();
    if (Math.abs(now - body.ts) > L.SIG_WINDOW_MS) throw new HttpError(401, "stale", { server_ms: now });
    if (!(await verifySig(body.owner_pub, body.sig, mboxOwnMessage(body.mbox, body.ts, body.nonce)))) {
      throw new HttpError(401, "bad_sig");
    }
    await limit(env.RL_KEY, b64uEncode(await keyId(body.owner_pub)));
  }
  if (route.relay === "guest") return json(200, await relayAnswer(relay, false, body.mbox));
  if (route.relay === "host") {
    count("do", "Mailbox.relayHost");
    const r = await mboxStub(env, body.mbox).relayHost({ body });
    return json(r.status, r.status === 200 ? await relayAnswer(relay, true, body.mbox) : r.body);
  }
  if (route.mbox) {
    count("do", `Mailbox.${route.mbox}`);
    const r = await mboxStub(env, body.mbox)[route.mbox]({ ip, src, body });
    return json(r.status, r.body);
  }
  count("do", `Hub.${route.hub}`);
  const r = await hubStub(env)[route.hub]({ ip, src, body });
  return json(r.status, r.body);
}

// The statistics tokens: Worker secrets STATS_TOKEN (the owner's) and STATS_TOKEN_IOSEFKA (the clinic bot's daily
// message; revoked on its own by deleting that secret). Each is used only when at least 32 characters; the route is
// off without any, and also without the player-counting secret STATS_SALT_KEY. Both sides are hashed first, so the
// constant-time compare also hides the token's length; every configured token is compared.
async function statsAuthorized(request, env) {
  const secrets = [env.STATS_TOKEN, env.STATS_TOKEN_IOSEFKA].filter((t) => typeof t === "string" && t.length >= L.STATS_TOKEN_MIN);
  if (secrets.length === 0 || !statsSecretOk(env.STATS_SALT_KEY)) return false;
  const m = /^Bearer ([\x21-\x7e]{1,512})$/.exec(request.headers.get("authorization") || "");
  if (!m) return false;
  const given = await crypto.subtle.digest("SHA-256", utf8(m[1]));
  let ok = false;
  for (const secret of secrets) {
    const want = await crypto.subtle.digest("SHA-256", utf8(secret));
    if (crypto.subtle.timingSafeEqual(given, want)) ok = true;
  }
  return ok;
}

async function readCapped(request, cap) {
  const len = request.headers.get("content-length");
  if (len !== null && (!/^\d{1,9}$/.test(len) || Number(len) > cap)) throw new HttpError(413, "too_large");
  if (!request.body) return new Uint8Array(0);
  const reader = request.body.getReader();
  const chunks = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    total += value.length;
    if (total > cap) {
      await reader.cancel().catch(() => {});
      throw new HttpError(413, "too_large");
    }
    chunks.push(value);
  }
  const out = new Uint8Array(total);
  let o = 0;
  for (const c of chunks) {
    out.set(c, o);
    o += c.length;
  }
  return out;
}

// NW-Sig: 1.<key_id>.<ts>.<nonce>.<sig>; NW-Pub: the 65-byte signing key (PROTOCOL 2.2).
const SIG_RE = /^1\.([A-Za-z0-9_-]{22})\.(\d{1,16})\.([A-Za-z0-9_-]{22})\.([A-Za-z0-9_-]{86})$/;

// The two headers' forms only (nothing is verified yet).
function sigParts(request) {
  const m = SIG_RE.exec(request.headers.get("nw-sig") || "");
  const signPub = b64uExact(request.headers.get("nw-pub") || "", 65);
  if (!m || !signPub) throw new HttpError(401, "bad_sig");
  const [, keyB64, tsText, nonceB64, sigB64] = m;
  const kid = b64uExact(keyB64, 16);
  const nonce = b64uExact(nonceB64, 16);
  const sig = b64uExact(sigB64, 64);
  if (!kid || !nonce || !sig) throw new HttpError(401, "bad_sig");
  return { keyB64, kid, tsText, nonceB64, sig, signPub };
}

async function verifyHttpSig(request, path, raw, parts) {
  const { keyB64, tsText, nonceB64, sig, signPub } = parts;
  const now = Date.now();
  const ts = Number(tsText);
  if (!Number.isSafeInteger(ts) || Math.abs(now - ts) > L.SIG_WINDOW_MS) throw new HttpError(401, "stale", { server_ms: now });
  if (b64uEncode(await keyId(signPub)) !== keyB64) throw new HttpError(401, "bad_sig");
  const msg = await httpSigMessage(request.method, path, tsText, nonceB64, raw, keyB64);
  if (!(await verifySig(signPub, sig, msg))) throw new HttpError(401, "bad_sig");
  return { keyB64, signPub, nonceB64, ts };
}

async function cached(key, seconds, ctx, produce) {
  const cache = caches.default;
  const hit = await cache.match(key);
  if (hit) return hit;
  const data = await produce();
  const res = new Response(JSON.stringify(data), {
    status: 200,
    headers: { "content-type": "application/json; charset=utf-8", "cache-control": `public, max-age=${seconds}` },
  });
  ctx.waitUntil(cache.put(key, res.clone()));
  return res;
}
