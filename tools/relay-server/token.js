// Relay tokens: the Worker signs them (tools/online-worker, POST /v1/relay/host and /v1/relay/guest), the relay server
// verifies them offline with the Worker's public key. Shared by both (the Worker imports this file), WebCrypto only, so
// it runs in Node 24 and in workerd alike. Format (PROTOCOL.md 11, tools/online-worker):
//
//   body  = u8(1) || u8(role) || party(16) || u64be(exp ms)          26 bytes; role 1 = host, 2 = guest
//   sig   = Ed25519(relay signing key, "nw-relay-token-v1" || body)  64 bytes
//   token = body || sig                                              90 bytes (b64u in JSON, raw on the relay's wire)
//   party = SHA-256("nw-relay-party-v1" || mailbox id)[0..16]        (the relay never sees the mailbox id itself)

export const TOKEN_VERSION = 1;
export const ROLE_HOST = 1;
export const ROLE_GUEST = 2;
export const BODY_LEN = 26;
export const TOKEN_LEN = BODY_LEN + 64;
export const TOKEN_TTL_MS = 20 * 60 * 1000; // a session is opened with it; keepalives keep the session, not the token
const MAX_AHEAD_MS = 60 * 60 * 1000; // a token valid further ahead than this is refused (a wrong clock, a forged TTL)

const enc = new TextEncoder();
const LABEL = enc.encode("nw-relay-token-v1");
const PARTY_LABEL = enc.encode("nw-relay-party-v1");
// PKCS#8 prefix of a raw 32-byte Ed25519 seed (RFC 8410).
const PKCS8_PREFIX = Uint8Array.from([0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20]);

export function concat(...parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let o = 0;
  for (const p of parts) {
    out.set(p, o);
    o += p.length;
  }
  return out;
}

export function b64u(bytes) {
  let s = "";
  for (const b of bytes) s += String.fromCharCode(b);
  return btoa(s).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

// Exact-length, canonical b64u (no padding, no other alphabet); null otherwise.
export function unb64u(text, len) {
  if (typeof text !== "string" || !/^[A-Za-z0-9_-]*$/.test(text)) return null;
  let bin;
  try {
    bin = atob(text.replace(/-/g, "+").replace(/_/g, "/") + "===".slice((text.length + 3) % 4));
  } catch {
    return null;
  }
  const out = Uint8Array.from(bin, (c) => c.charCodeAt(0));
  if (len !== undefined && out.length !== len) return null;
  return b64u(out) === text ? out : null;
}

export async function partyId(mbox) {
  const h = new Uint8Array(await crypto.subtle.digest("SHA-256", concat(PARTY_LABEL, mbox)));
  return h.slice(0, 16);
}

export function tokenBody(role, party, expMs) {
  const b = new Uint8Array(BODY_LEN);
  b[0] = TOKEN_VERSION;
  b[1] = role;
  b.set(party, 2);
  new DataView(b.buffer).setBigUint64(18, BigInt(expMs));
  return b;
}

export const signedMessage = (body) => concat(LABEL, body);

export async function importSigner(seed) {
  return crypto.subtle.importKey("pkcs8", concat(PKCS8_PREFIX, seed), { name: "Ed25519" }, true, ["sign"]);
}

export async function importVerifier(pub) {
  return crypto.subtle.importKey("raw", pub, { name: "Ed25519" }, false, ["verify"]);
}

// The public key of a seed (DEPLOY.md, tests).
export async function publicOf(seed) {
  const jwk = await crypto.subtle.exportKey("jwk", await importSigner(seed));
  return unb64u(jwk.x, 32);
}

export async function mintToken(signer, role, party, expMs) {
  const body = tokenBody(role, party, expMs);
  const sig = new Uint8Array(await crypto.subtle.sign({ name: "Ed25519" }, signer, signedMessage(body)));
  return concat(body, sig);
}

// {role, party, exp} or {error: "bad_token" | "expired"}. Cheap checks first; the signature last.
export async function verifyToken(verifier, token, nowMs) {
  if (!(token instanceof Uint8Array) || token.length !== TOKEN_LEN || token[0] !== TOKEN_VERSION) return { error: "bad_token" };
  const role = token[1];
  if (role !== ROLE_HOST && role !== ROLE_GUEST) return { error: "bad_token" };
  const exp = Number(new DataView(token.buffer, token.byteOffset, token.length).getBigUint64(18));
  if (exp <= nowMs) return { error: "expired" };
  if (exp > nowMs + MAX_AHEAD_MS) return { error: "bad_token" };
  const body = token.subarray(0, BODY_LEN);
  const ok = await crypto.subtle.verify({ name: "Ed25519" }, verifier, token.subarray(BODY_LEN), signedMessage(body));
  if (!ok) return { error: "bad_token" };
  return { role, party: token.slice(2, 18), exp };
}
