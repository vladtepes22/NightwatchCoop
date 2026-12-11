// PROTOCOL.md section 1 in WebCrypto. Runs in the Workers runtime and in Node (scripts/vectors.mjs).
// The Worker itself only verifies signatures and derives ids; the rest serves the tests and the shared vectors.

import { concat, utf8, u64be, u32be, u16be, hex, b64uEncode } from "./bytes.js";

const subtle = crypto.subtle;
const ECDSA = { name: "ECDSA", namedCurve: "P-256" };
const ECDSA_SHA256 = { name: "ECDSA", hash: "SHA-256" };
const ECDH = { name: "ECDH", namedCurve: "P-256" };

// ---- hashes, ids, friend codes (1.1, 1.2) ----

export async function sha256(bytes) {
  return new Uint8Array(await subtle.digest("SHA-256", bytes));
}

export async function keyId(signPub) {
  return (await sha256(signPub)).slice(0, 16);
}

export const CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

// The 16 symbols of a friend code (no prefix, no dashes).
export async function friendSymbols(signPub) {
  const h = await sha256(signPub);
  let acc = 0n;
  for (let i = 0; i < 10; i++) acc = (acc << 8n) | BigInt(h[i]);
  let out = ""; // 80 bits, most significant first, 5 bits per symbol
  for (let i = 15; i >= 0; i--) out += CODE_ALPHABET[Number((acc >> BigInt(i * 5)) & 31n)];
  return out;
}

export function formatFriendCode(symbols) {
  return `NWF-${symbols.slice(0, 4)}-${symbols.slice(4, 8)}-${symbols.slice(8, 12)}-${symbols.slice(12, 16)}`;
}

export async function friendCode(signPub) {
  return formatFriendCode(await friendSymbols(signPub));
}

// Parse per 1.2: case-insensitive, spaces and dashes ignored, NWF prefix required, exactly 16 alphabet symbols.
// Returns the 16 symbols or null.
export function parseFriendCode(text) {
  if (typeof text !== "string" || text.length > 64) return null;
  // ASCII only, before any case folding (U+017F would upper-case to "S").
  if (!/^[\x20-\x7e]*$/.test(text)) return null;
  const s = text.replace(/[ -]/g, "").toUpperCase();
  if (!s.startsWith("NWF")) return null;
  const body = s.slice(3);
  if (body.length !== 16) return null;
  for (const c of body) if (!CODE_ALPHABET.includes(c)) return null;
  return body;
}

// ---- registration work (1.13) ----

export const workMessage = (keyId16, day, n8) => concat(utf8("nw-pow-v1"), keyId16, u32be(day), n8);

// Leading zero bits of a hash.
export function zeroBits(h) {
  let bits = 0;
  for (const b of h) {
    if (b !== 0) return bits + Math.clz32(b) - 24;
    bits += 8;
  }
  return bits;
}

// The work a counter proves for a key id and day: the zero bits of one SHA-256.
export async function workBits(keyId16, day, n8) {
  return zeroBits(await sha256(workMessage(keyId16, day, n8)));
}

// Tests and scripts: the first counter from `start` upwards (u64be) that proves `bits`.
export async function workSolve(keyId16, day, bits, start = 0) {
  for (let i = start; ; i++) {
    const n = u64be(i);
    if ((await workBits(keyId16, day, n)) >= bits) return n;
  }
}

// ---- keys and signatures ----

export async function importVerifyKey(pub65) {
  return subtle.importKey("raw", pub65, ECDSA, false, ["verify"]);
}

// Returns false for an invalid key, a wrong-length signature or a failed verification (never throws).
export async function verifySig(pub65, sig64, message) {
  if (!pub65 || pub65.length !== 65 || pub65[0] !== 4 || !sig64 || sig64.length !== 64) return false;
  try {
    const key = await importVerifyKey(pub65);
    return await subtle.verify(ECDSA_SHA256, key, sig64, message);
  } catch {
    return false;
  }
}

export async function sign(privKey, message) {
  return new Uint8Array(await subtle.sign(ECDSA_SHA256, privKey, message));
}

export async function generateSignPair() {
  const kp = await subtle.generateKey(ECDSA, true, ["sign", "verify"]);
  return { priv: kp.privateKey, pub: new Uint8Array(await subtle.exportKey("raw", kp.publicKey)) };
}

export async function generateDhPair() {
  const kp = await subtle.generateKey(ECDH, true, ["deriveBits"]);
  return { priv: kp.privateKey, pub: new Uint8Array(await subtle.exportKey("raw", kp.publicKey)) };
}

function jwkFrom(d, pub) {
  return {
    kty: "EC",
    crv: "P-256",
    d: b64uEncode(d),
    x: b64uEncode(pub.slice(1, 33)),
    y: b64uEncode(pub.slice(33, 65)),
    ext: true,
  };
}

// Import a fixed private scalar (32 B) with its public key (65 B) for vectors and tests.
export async function importSignPriv(d, pub) {
  return subtle.importKey("jwk", jwkFrom(d, pub), ECDSA, true, ["sign"]);
}

export async function importDhPriv(d, pub) {
  return subtle.importKey("jwk", jwkFrom(d, pub), ECDH, true, ["deriveBits"]);
}

export async function exportPrivScalar(privKey) {
  const jwk = await subtle.exportKey("jwk", privKey);
  return b64uToBytesLoose(jwk.d);
}

function b64uToBytesLoose(s) {
  const bin = atob(s.replace(/-/g, "+").replace(/_/g, "/") + "===".slice((s.length + 3) % 4));
  return Uint8Array.from(bin, (c) => c.charCodeAt(0));
}

// P-256 group order, for the high-S variant of a signature (1.1: verifiers accept both).
export const P256_N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551n;

export function highSVariant(sig64) {
  let s = 0n;
  for (let i = 32; i < 64; i++) s = (s << 8n) | BigInt(sig64[i]);
  let t = P256_N - s;
  const out = sig64.slice();
  for (let i = 63; i >= 32; i--) {
    out[i] = Number(t & 0xffn);
    t >>= 8n;
  }
  return out;
}

// ---- signed messages ----

export const dhSigMessage = (dhPub) => concat(utf8("nw-dh-v1"), dhPub);

// 1.10. ts is the decimal ms value; nonceB64u and keyIdB64u are the header's texts.
export async function httpSigMessage(method, path, ts, nonceB64u, body, keyIdB64u) {
  const bodyHash = hex(await sha256(body));
  return utf8(`nw-http-v1\n${method}\n${path}\n${ts}\n${nonceB64u}\n${bodyHash}\n${keyIdB64u}`);
}

export const wsSigMessage = (nonce32, keyId16) => concat(utf8("nw-ws-v1"), nonce32, keyId16);

export const helloSigMessage = (mbox, sessPub, t) => concat(utf8("nw-hello-v1"), mbox, sessPub, u64be(t));

export const mboxOwnMessage = (mbox, ts, nonce16) => concat(utf8("nw-mbox-own-v1"), mbox, u64be(ts), nonce16);

// PROTOCOL.md 3.4 (the Worker's section): binds a lobby row's session key to the host identity.
export const lobbySessMessage = (rowId, sessPub) => concat(utf8("nw-lobby-v1"), rowId, sessPub);

// 1.9: a guest's or member's recipient tag from its per-join ECDH public key.
export async function recipientTag(joinPub65) {
  return (await sha256(concat(utf8("nw-tag-v1"), joinPub65))).slice(0, 16);
}

// ---- KDFs (1.3) ----

async function hmac(key, data) {
  const k = await subtle.importKey("raw", key, { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
  return new Uint8Array(await subtle.sign("HMAC", k, data));
}

export async function hmacSha256(key, data) {
  return hmac(key, data);
}

export async function hkdfExtract(salt, ikm) {
  return hmac(salt.length ? salt : new Uint8Array(32), ikm);
}

export async function hkdfExpand(prk, info, len) {
  const out = new Uint8Array(len);
  let t = new Uint8Array(0);
  let o = 0;
  for (let i = 1; o < len; i++) {
    t = await hmac(prk, concat(t, info, new Uint8Array([i])));
    const n = Math.min(t.length, len - o);
    out.set(t.subarray(0, n), o);
    o += n;
  }
  return out;
}

export async function hkdf(ikm, salt, info, len) {
  return hkdfExpand(await hkdfExtract(salt, ikm), info, len);
}

export async function pbkdf2(password, salt, iterations, len) {
  const k = await subtle.importKey("raw", password, "PBKDF2", false, ["deriveBits"]);
  return new Uint8Array(await subtle.deriveBits({ name: "PBKDF2", hash: "SHA-256", salt, iterations }, k, len * 8));
}

// ---- AEAD (1.4) ----

export const ZERO16 = new Uint8Array(16);

export function aad(kind, context, recipient) {
  return concat(utf8("nw"), new Uint8Array([1, kind]), context, recipient);
}

export async function aeadSeal(key32, nonce12, aadBytes, plaintext) {
  const k = await subtle.importKey("raw", key32, "AES-GCM", false, ["encrypt"]);
  const ct = new Uint8Array(await subtle.encrypt({ name: "AES-GCM", iv: nonce12, additionalData: aadBytes, tagLength: 128 }, k, plaintext));
  return concat(nonce12, ct);
}

export async function aeadOpen(key32, aadBytes, sealed) {
  if (sealed.length < 28) throw new Error("short");
  const k = await subtle.importKey("raw", key32, "AES-GCM", false, ["decrypt"]);
  return new Uint8Array(
    await subtle.decrypt({ name: "AES-GCM", iv: sealed.slice(0, 12), additionalData: aadBytes, tagLength: 128 }, k, sealed.slice(12)),
  );
}

// ---- ECDH, seal (1.5), friend channel (1.6) ----

export async function ecdh(privKey, pub65) {
  const pub = await subtle.importKey("raw", pub65, ECDH, false, []);
  return new Uint8Array(await subtle.deriveBits({ name: "ECDH", public: pub }, privKey, 256));
}

// opts.ephemeral = {priv, pub} and opts.nonce fix the random parts (vectors only).
export async function seal(rPub, kind, context, recipient, plaintext, opts = {}) {
  const e = opts.ephemeral ?? (await generateDhPair());
  const shared = await ecdh(e.priv, rPub);
  const k = await hkdf(shared, concat(e.pub, rPub), utf8("nw-seal-v1"), 32);
  const nonce = opts.nonce ?? crypto.getRandomValues(new Uint8Array(12));
  return concat(e.pub, await aeadSeal(k, nonce, aad(kind, context, recipient), plaintext));
}

export async function open(rPriv, rPub, kind, context, recipient, sealed) {
  const ePub = sealed.slice(0, 65);
  const shared = await ecdh(rPriv, ePub); // throws on an invalid point
  const k = await hkdf(shared, concat(ePub, rPub), utf8("nw-seal-v1"), 32);
  return aeadOpen(k, aad(kind, context, recipient), sealed.slice(65));
}

function compareBytes(a, b) {
  for (let i = 0; i < Math.min(a.length, b.length); i++) if (a[i] !== b[i]) return a[i] - b[i];
  return a.length - b.length;
}

export async function friendKey(myDhPriv, theirDhPub, signPubA, signPubB) {
  const ikm = await ecdh(myDhPriv, theirDhPub);
  const [lo, hi] = compareBytes(signPubA, signPubB) <= 0 ? [signPubA, signPubB] : [signPubB, signPubA];
  const salt = await sha256(concat(lo, hi));
  return hkdf(ikm, salt, utf8("nightwatch/friend/v1"), 32);
}

// ---- status (1.7) ----

export async function statusBody(ck, senderKeyId, json, nonce) {
  return aeadSeal(ck, nonce, aad(5, senderKeyId, ZERO16), utf8(json));
}

export async function statusWrap(kAF, senderKeyId, friendKeyId, ck, nonce) {
  return aeadSeal(kAF, nonce, aad(6, senderKeyId, friendKeyId), ck);
}

// ---- mailbox (1.8) ----

export function mailboxInput(secret, port, password) {
  const pw = utf8((password ?? "").normalize("NFC"));
  return concat(new Uint8Array([secret.length]), secret, u16be(port), u16be(pw.length), pw);
}

export async function mailboxDerive(secret, port, password) {
  const P = mailboxInput(secret, port, password);
  const master = await pbkdf2(P, utf8("nightwatch/mailbox/v1"), 600000, 32);
  return { P, master, ...(await mailboxFromMaster(master)) };
}

export async function mailboxFromMaster(master) {
  return { mbox: await hkdfExpand(master, utf8("id"), 16), mkey: await hkdfExpand(master, utf8("aead"), 32) };
}

// ---- gate (1.12) ----

export async function gateKey(password, rowSalt) {
  return pbkdf2(utf8(password.normalize("NFC")), concat(utf8("nightwatch/gate/v1"), rowSalt), 600000, 32);
}

export async function gateAnswer(kPw, nonce32, guestKeyId, rowId) {
  return hmac(kPw, concat(utf8("nw-gate-v1"), nonce32, guestKeyId, rowId));
}
