// Shared crypto vectors (PROTOCOL.md 1; schema in test/vectors/README.md).
//   node scripts/vectors.mjs --write   writes test/vectors/js.json from fixed keys and inputs
//   node scripts/vectors.mjs --check   checks js.json and, if present, cs.json (every entry, PBKDF2 included)

import { createECDH, createHash, hkdfSync, createPublicKey, verify as nodeVerify } from "node:crypto";
import { readFileSync, writeFileSync, existsSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { dirname, join } from "node:path";
import { hex, fromHex, utf8, b64uEncode, concat, u64be } from "../src/bytes.js";
import * as C from "../src/nwcrypto.js";
import { checkVectors } from "../test/vectors/check.js";
import * as B from "../src/broadcast.js";
import { sign as edSign, publicOf as edPublicOf } from "./broadcast-sign.mjs";

const dir = join(dirname(fileURLToPath(import.meta.url)), "..", "test", "vectors");

// A fixed P-256 key from a label: d = SHA-256(label) (below the group order for every label used here).
function fixedKey(label) {
  const d = createHash("sha256").update(`nw-vector-key/${label}`).digest();
  if (BigInt(`0x${d.toString("hex")}`) >= C.P256_N) throw new Error(`label ${label} gives d >= n`);
  const ecdh = createECDH("prime256v1");
  ecdh.setPrivateKey(d);
  return { d: new Uint8Array(d), pub: new Uint8Array(ecdh.getPublicKey(null, "uncompressed")) };
}
const fixedBytes = (label, n) => new Uint8Array(createHash("sha256").update(`nw-vector-bytes/${label}`).digest()).slice(0, n);

async function generate() {
  const keys = {};
  for (const l of ["A_sign", "A_dh", "B_sign", "B_dh", "H_sign", "R_dh", "E_dh", "S_dh"]) keys[l] = fixedKey(l);
  const signer = async (l) => C.importSignPriv(keys[l].d, keys[l].pub);
  const dhPriv = async (l) => C.importDhPriv(keys[l].d, keys[l].pub);
  const A = await signer("A_sign");
  const Hk = await signer("H_sign");
  const aKey = await C.keyId(keys.A_sign.pub);
  const bKey = await C.keyId(keys.B_sign.pub);
  const v = [];
  const add = (name, op, inp, out) => v.push({ name, op, in: inp, out });
  const sigVec = async (name, op, inp, priv, message, pubHex) => {
    const sig = await C.sign(priv, message);
    add(name, op, { ...inp, sig: hex(sig) }, { message: hex(message), valid: true });
    const bad = sig.slice();
    bad[5] ^= 0x01;
    add(`${name} (flipped bit)`, op, { ...inp, sig: hex(bad) }, { message: hex(message), valid: false });
    return { sig, pubHex };
  };

  // 1.1, 1.2
  for (const l of ["A_sign", "B_sign", "H_sign"]) {
    add(`key_id ${l}`, "key_id", { sign_pub: hex(keys[l].pub) }, { key_id: hex(await C.keyId(keys[l].pub)) });
    add(`friend_code ${l}`, "friend_code", { sign_pub: hex(keys[l].pub) }, { code: await C.friendCode(keys[l].pub) });
  }
  const code = await C.friendCode(keys.A_sign.pub);
  const sym = code.replace(/^NWF-/, "").replace(/-/g, "");
  for (const [n, text, symbols] of [
    ["canonical", code, sym],
    ["lower case with spaces", code.toLowerCase().replace(/-/g, " "), sym],
    ["no dashes", `NWF${sym}`, sym],
    ["missing prefix", sym, null],
    ["15 symbols", `NWF-${sym.slice(0, 15)}`, null],
    ["17 symbols", `NWF-${sym}0`, null],
    ["letter I (not in the alphabet)", `NWF-${sym.slice(0, 15)}I`, null],
    ["letter U (not in the alphabet)", `NWF-${sym.slice(0, 15)}U`, null],
    ["other separator", `NWF_${sym}`, null],
    ["non-ASCII long s that upper-cases to S", `NWF-${sym.slice(0, 15)}ſ`, null],
    ["fullwidth digit", `NWF-${sym.slice(0, 15)}０`, null],
    ["non-breaking space", `NWF-${sym.slice(0, 4)} ${sym.slice(4)}`, null],
  ]) add(`friend_code_parse ${n}`, "friend_code_parse", { text }, { symbols });

  // signatures
  await sigVec("dh_sig A", "dh_sig", { sign_pub: hex(keys.A_sign.pub), dh_pub: hex(keys.A_dh.pub) }, A, C.dhSigMessage(keys.A_dh.pub));
  {
    const body = '{"to":"AAAAAAAAAAAAAAAAAAAAAA","note":"x"}';
    const nonce = b64uEncode(fixedBytes("http-nonce", 16));
    const ts = "1765400000123";
    const msg = await C.httpSigMessage("POST", "/v1/friends/request", ts, nonce, utf8(body), b64uEncode(aKey));
    const sig = await C.sign(A, msg);
    const inp = { method: "POST", path: "/v1/friends/request", ts, nonce, body, key_id: hex(aKey), sign_pub: hex(keys.A_sign.pub) };
    add("http_sig request", "http_sig", { ...inp, sig: hex(sig) }, {
      message: hex(msg), header: `1.${b64uEncode(aKey)}.${ts}.${nonce}.${b64uEncode(sig)}`, valid: true,
    });
    const bad = sig.slice();
    bad[40] ^= 0x80;
    add("http_sig request (flipped bit)", "http_sig", { ...inp, sig: hex(bad) }, {
      message: hex(msg), header: `1.${b64uEncode(aKey)}.${ts}.${nonce}.${b64uEncode(bad)}`, valid: false,
    });
    const emptyMsg = await C.httpSigMessage("POST", "/v1/friends/list", ts, nonce, utf8("{}"), b64uEncode(aKey));
    const sig2 = await C.sign(A, emptyMsg);
    add("http_sig list", "http_sig", { ...inp, path: "/v1/friends/list", body: "{}", sig: hex(sig2) }, {
      message: hex(emptyMsg), header: `1.${b64uEncode(aKey)}.${ts}.${nonce}.${b64uEncode(sig2)}`, valid: true,
    });
  }
  const wsNonce = fixedBytes("ws-nonce", 32);
  await sigVec("ws_sig A", "ws_sig", { sign_pub: hex(keys.A_sign.pub), nonce: hex(wsNonce), key_id: hex(aKey) }, A, C.wsSigMessage(wsNonce, aKey));
  {
    const m = utf8("nw-high-s-check");
    const sig = await C.sign(A, m);
    add("high_s A", "high_s", { sign_pub: hex(keys.A_sign.pub), message: hex(m), sig: hex(sig) }, { valid: true });
  }
  const mbox = fixedBytes("mbox", 16);
  const t = 1765400000456;
  await sigVec("hello_sig H", "hello_sig", { sign_pub: hex(keys.H_sign.pub), mbox: hex(mbox), sess_pub: hex(keys.S_dh.pub), t }, Hk, C.helloSigMessage(mbox, keys.S_dh.pub, t));
  const ownNonce = fixedBytes("own-nonce", 16);
  await sigVec("mbox_own_sig H", "mbox_own_sig", { owner_pub: hex(keys.H_sign.pub), mbox: hex(mbox), ts: t, nonce: hex(ownNonce) }, Hk, C.mboxOwnMessage(mbox, t, ownNonce));
  const rowId = fixedBytes("row-id", 16);
  await sigVec("lobby_sess_sig H", "lobby_sess_sig", { sign_pub: hex(keys.H_sign.pub), row_id: hex(rowId), sess_pub: hex(keys.S_dh.pub) }, Hk, C.lobbySessMessage(rowId, keys.S_dh.pub));

  add("tag of a per-join key", "tag", { join_pub: hex(keys.E_dh.pub) }, { tag: hex(await C.recipientTag(keys.E_dh.pub)) });

  // KDFs
  {
    const ikm = fixedBytes("hkdf-ikm", 22);
    const salt = fixedBytes("hkdf-salt", 13);
    const info = utf8("nw-test-info");
    add("hkdf 42", "hkdf", { ikm: hex(ikm), salt: hex(salt), info: hex(info), len: 42 }, { okm: hex(await C.hkdf(ikm, salt, info, 42)) });
    add("hkdf empty salt", "hkdf", { ikm: hex(ikm), salt: "", info: hex(info), len: 32 }, { okm: hex(await C.hkdf(ikm, new Uint8Array(0), info, 32)) });
    const prk = fixedBytes("hkdf-prk", 32);
    add("hkdf_expand id", "hkdf_expand", { prk: hex(prk), info: hex(utf8("id")), len: 16 }, { okm: hex(await C.hkdfExpand(prk, utf8("id"), 16)) });
    add("hkdf_expand 80", "hkdf_expand", { prk: hex(prk), info: hex(utf8("aead")), len: 80 }, { okm: hex(await C.hkdfExpand(prk, utf8("aead"), 80)) });
    const pw = utf8("password");
    const ps = utf8("nightwatch/test");
    add("pbkdf2 600000", "pbkdf2", { password: hex(pw), salt: hex(ps), iterations: 600000, len: 32 }, { dk: hex(await C.pbkdf2(pw, ps, 600000, 32)) });
  }

  // AEAD
  const ctx16 = fixedBytes("context", 16);
  const rcp16 = fixedBytes("recipient", 16);
  add("aad kind 6", "aad", { kind: 6, context: hex(ctx16), recipient: hex(rcp16) }, { aad: hex(C.aad(6, ctx16, rcp16)) });
  add("aad kind 1 zeros", "aad", { kind: 1, context: hex(mbox), recipient: hex(C.ZERO16) }, { aad: hex(C.aad(1, mbox, C.ZERO16)) });
  {
    const key = fixedBytes("aead-key", 32);
    const nonce = fixedBytes("aead-nonce", 12);
    const pt = '{"t":1765400000789,"id":"AAAAAAAAAAAAAAAAAAAAAA","x":"café"}';
    for (const kind of [1, 7]) {
      const sealed = await C.aeadSeal(key, nonce, C.aad(kind, ctx16, kind === 1 ? C.ZERO16 : rcp16), utf8(pt));
      add(`aead kind ${kind}`, "aead", { key: hex(key), nonce: hex(nonce), kind, context: hex(ctx16), recipient: hex(kind === 1 ? C.ZERO16 : rcp16), plaintext: pt }, { sealed: hex(sealed) });
    }
  }

  // ECDH, seal, friend key
  add("ecdh A_dh x B_dh", "ecdh", { a_priv: hex(keys.A_dh.d), a_pub: hex(keys.A_dh.pub), b_pub: hex(keys.B_dh.pub) }, { shared: hex(await C.ecdh(await dhPriv("A_dh"), keys.B_dh.pub)) });
  {
    const e = { priv: await dhPriv("E_dh"), pub: keys.E_dh.pub };
    const nonce = fixedBytes("seal-nonce", 12);
    const pt = '{"t":1765400000999,"id":"BBBBBBBBBBBBBBBBBBBBBB","code":"guest-code"}';
    const sealed = await C.seal(keys.R_dh.pub, 2, mbox, C.ZERO16, utf8(pt), { ephemeral: e, nonce });
    add("seal kind 2", "seal", {
      r_priv: hex(keys.R_dh.d), r_pub: hex(keys.R_dh.pub), e_priv: hex(keys.E_dh.d), e_pub: hex(keys.E_dh.pub),
      nonce: hex(nonce), kind: 2, context: hex(mbox), recipient: hex(C.ZERO16), plaintext: pt,
    }, { sealed: hex(sealed) });
  }
  const kAB = await C.friendKey(await dhPriv("A_dh"), keys.B_dh.pub, keys.A_sign.pub, keys.B_sign.pub);
  add("friend_key A B", "friend_key", {
    a_dh_priv: hex(keys.A_dh.d), a_dh_pub: hex(keys.A_dh.pub), b_dh_priv: hex(keys.B_dh.d), b_dh_pub: hex(keys.B_dh.pub),
    a_sign_pub: hex(keys.A_sign.pub), b_sign_pub: hex(keys.B_sign.pub),
  }, { key: hex(kAB) });
  {
    const ck = fixedBytes("status-ck", 32);
    const json = '{"t":1765400001000,"id":"CCCCCCCCCCCCCCCCCCCCCC","state":"hosting","name":"Player"}';
    const bn = fixedBytes("status-body-nonce", 12);
    const wn = fixedBytes("status-wrap-nonce", 12);
    add("status A to B", "status", {
      ck: hex(ck), sender_key_id: hex(aKey), json, body_nonce: hex(bn), friend_key: hex(kAB), friend_key_id: hex(bKey), wrap_nonce: hex(wn),
    }, { body: hex(await C.statusBody(ck, aKey, json, bn)), wrap: hex(await C.statusWrap(kAB, aKey, bKey, ck, wn)) });
  }

  // mailbox (1.8)
  for (const [name, secret, port, password] of [
    ["6-byte secret, no password, port 9307", fixedBytes("secret6", 6), 9307, ""],
    ["4-byte secret, password hunter, port 9400", fixedBytes("secret4", 4), 9400, "hunter"],
    ["4-byte secret, decomposed non-ASCII password (NFC applies)", fixedBytes("secret4", 4), 9400, "Café Ångström \u{1F319}"],
    ["4-byte secret, composed form of the same password", fixedBytes("secret4", 4), 9400, "Café Ångström \u{1F319}"],
  ]) {
    const d = await C.mailboxDerive(secret, port, password);
    add(`mailbox ${name}`, "mailbox", { secret: hex(secret), port, password }, { P: hex(d.P), master: hex(d.master), mbox: hex(d.mbox), mkey: hex(d.mkey) });
  }

  // gate (1.12)
  {
    const rowSalt = fixedBytes("row-salt", 16);
    const nonce = fixedBytes("gate-nonce", 32);
    const k = await C.gateKey("hunter", rowSalt);
    add("gate hunter", "gate", { password: "hunter", row_salt: hex(rowSalt), nonce: hex(nonce), guest_key_id: hex(bKey), row_id: hex(rowId) }, {
      k_pw: hex(k), answer: hex(await C.gateAnswer(k, nonce, bKey, rowId)),
    });
  }

  // registration work (1.13): counter 0, and the first counters from 0 that prove 12 and 18 bits for A on a fixed day;
  // the 18-bit counter again under B's key and on the next day (work is for one key and one day)
  {
    const day = 20797;
    const first = (bits) => {
      for (let i = 0; ; i++) {
        const n = u64be(i);
        if (C.zeroBits(createHash("sha256").update(C.workMessage(aKey, day, n)).digest()) >= bits) return n;
      }
    };
    const work = async (name, keyId, d, n) => {
      const message = C.workMessage(keyId, d, n);
      const hash = await C.sha256(message);
      add(`work ${name}`, "work", { key_id: hex(keyId), day: d, n: hex(n) }, { message: hex(message), hash: hex(hash), bits: C.zeroBits(hash) });
    };
    const n18 = first(18);
    await work("counter 0", aKey, day, u64be(0));
    await work("12 bits", aKey, day, first(12));
    await work("18 bits", aKey, day, n18);
    await work("the 18-bit counter under another key", bKey, day, n18);
    await work("the 18-bit counter on the next day", aKey, day + 1, n18);
  }

  // 12 owner broadcasts: Ed25519 (deterministic) under the seed SHA-256("nw-vector-key/BC_sign"); the text rules
  {
    const seed = new Uint8Array(createHash("sha256").update("nw-vector-key/BC_sign").digest());
    const pub = await edPublicOf(seed);
    const bc = async (name, id, text, issued, expires, level) => {
      const message = B.signedBytes(id, text, issued, expires, level);
      const sig = await edSign(seed, message);
      const inp = { pub: hex(pub), id: hex(id), text, issued_ms: issued, expires_ms: expires, level };
      add(name, "broadcast_sig", { ...inp, sig: hex(sig) }, { message: hex(message), valid: true });
      const bad = sig.slice();
      bad[5] ^= 0x01;
      add(`${name} (flipped bit)`, "broadcast_sig", { ...inp, sig: hex(bad) }, { message: hex(message), valid: false });
    };
    const t0 = 1797000000000;
    await bc("info", fixedBytes("bc-id-1", 16), "Beta 4 is out", t0, t0 + 86_400_000, "info");
    await bc("warning, 3 lines, non-ASCII", fixedBytes("bc-id-2", 16), "Relay down \u2013 one hour.\nCaf\u00e9 \u{1F56F}\nThanks", t0, t0 + 14 * 86_400_000, "warning");
    for (const [name, text, ok] of BROADCAST_TEXTS) add(name, "broadcast_text", { text }, { ok });
  }

  const keyOut = Object.fromEntries(Object.entries(keys).map(([l, k]) => [l, { d: hex(k.d), pub: hex(k.pub) }]));
  return { schema: 1, producer: "js", keys: keyOut, vectors: v };
}

// broadcast_text cases (PROTOCOL 12): [name, text, ok]. Every launcher and the Worker must agree on each.
const BROADCAST_TEXTS = [
  ["plain", "Beta 4 is out", true],
  ["280 characters", "x".repeat(280), true],
  ["281 characters", "x".repeat(281), false],
  ["280 emoji (560 UTF-16 units)", "\u{1F56F}".repeat(280), true],
  ["3 lines", "a\nb\nc", true],
  ["4 lines", "a\nb\nc\nd", false],
  ["empty middle line", "a\n\nc", true],
  ["tab", "a\tb", false],
  ["CR LF", "a\r\nb", false],
  ["NUL", "a\u0000b", false],
  ["DEL", "a\u007fb", false],
  ["C1 NEL", "a\u0085b", false],
  ["bidi override", "a\u202eb", false],
  ["zero width space", "a\u200bb", false],
  ["byte order mark", "\ufeffa", false],
  ["line separator", "a\u2028b", false],
  ["private use", "a\ue000b", false],
  ["no-break space", "a\u00a0b", true],
  ["combining mark", "e\u0301", true],
  ["spaces and line feeds only", " \n ", false],
  ["empty", "", false],
  ["a URL is text", "See https://example.invalid/x?a=1 <b>not bold</b>", true],
];

// A second opinion from node:crypto (OpenSSL) on the parts our WebCrypto code builds by hand:
// HKDF (RFC 5869 case 1 and every hkdf vector) and P1363 signature verification.
function independent(file) {
  const fails = [];
  const rfc = hkdfSync("sha256", fromHex("0b".repeat(22)), fromHex("000102030405060708090a0b0c"), fromHex("f0f1f2f3f4f5f6f7f8f9"), 42);
  const want = "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865";
  if (Buffer.from(rfc).toString("hex") !== want) fails.push("RFC 5869 case 1");
  for (const v of file.vectors) {
    if (v.op === "hkdf") {
      const okm = hkdfSync("sha256", fromHex(v.in.ikm), fromHex(v.in.salt), fromHex(v.in.info), v.in.len);
      if (Buffer.from(okm).toString("hex") !== v.out.okm) fails.push(`${v.name}: node hkdf differs`);
    }
    if (v.op === "broadcast_sig") {
      const pub = createPublicKey({ key: { kty: "OKP", crv: "Ed25519", x: b64uEncode(fromHex(v.in.pub)) }, format: "jwk" });
      const ok = nodeVerify(null, fromHex(v.out.message), pub, fromHex(v.in.sig));
      if (ok !== v.out.valid) fails.push(`${v.name}: node verify says ${ok}`);
    }
    if (["dh_sig", "ws_sig", "http_sig", "hello_sig", "mbox_own_sig", "lobby_sess_sig"].includes(v.op)) {
      const pub = createPublicKey({ key: ecPubDer(fromHex(v.in.sign_pub ?? v.in.owner_pub)), format: "der", type: "spki" });
      const ok = nodeVerify("sha256", fromHex(v.out.message), { key: pub, dsaEncoding: "ieee-p1363" }, fromHex(v.in.sig));
      if (ok !== v.out.valid) fails.push(`${v.name}: node verify says ${ok}`);
    }
  }
  return fails;
}

// SPKI DER for an uncompressed P-256 point.
function ecPubDer(pub) {
  const prefix = fromHex("3059301306072a8648ce3d020106082a8648ce3d030107034200");
  return Buffer.concat([Buffer.from(prefix), Buffer.from(pub)]);
}

const mode = process.argv[2];
if (mode === "--write") {
  const file = await generate();
  writeFileSync(join(dir, "js.json"), JSON.stringify(file, null, 1) + "\n");
  const fails = await checkVectors(file);
  console.log(`js.json: ${file.vectors.length} vectors written, ${fails.length} failures`);
  if (fails.length) process.exit(1);
} else if (mode === "--check") {
  let bad = 0;
  for (const name of ["js.json", "cs.json"]) {
    const path = join(dir, name);
    if (!existsSync(path)) {
      console.log(`${name}: absent, skipped`);
      continue;
    }
    const file = JSON.parse(readFileSync(path, "utf8"));
    const fails = [...(await checkVectors(file)), ...independent(file)];
    console.log(`${name}: ${file.vectors.length} vectors, ${fails.length} failures`);
    for (const f of fails.slice(0, 20)) console.log(`  ${f}`);
    bad += fails.length;
  }
  if (bad) process.exit(1);
} else {
  console.log("usage: node scripts/vectors.mjs --write | --check");
  process.exit(2);
}

export { fromHex, concat };
