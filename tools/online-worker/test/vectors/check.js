// Checks a vector file (README.md in this folder) with WebCrypto; runs in Node and in the Workers runtime.
// Returns a list of failures ("name: what"); empty = all entries pass.

import { fromHex, hex, utf8, b64uEncode, b64uExact, concat } from "../../src/bytes.js";
import * as C from "../../src/nwcrypto.js";
import * as B from "../../src/broadcast.js";

const H = (s) => fromHex(s);

export async function checkVectors(file, opts = {}) {
  const fails = [];
  const seen = new Set();
  if (file.schema !== 1 || !Array.isArray(file.vectors)) return ["file: schema 1 with a vectors array expected"];
  for (const v of file.vectors) {
    seen.add(v.op);
    try {
      const why = await checkOne(v, opts);
      if (why) fails.push(`${v.name}: ${why}`);
    } catch (e) {
      fails.push(`${v.name}: threw ${e?.message ?? e}`);
    }
  }
  for (const op of REQUIRED_OPS) if (!seen.has(op)) fails.push(`file: no vector of op ${op}`);
  return fails;
}

export const REQUIRED_OPS = [
  "key_id", "friend_code", "friend_code_parse", "dh_sig", "http_sig", "ws_sig", "high_s", "hello_sig", "mbox_own_sig",
  "lobby_sess_sig", "hkdf", "hkdf_expand", "pbkdf2", "aad", "aead", "ecdh", "seal", "friend_key", "status", "mailbox", "gate", "work",
  "broadcast_sig", "broadcast_text",
];

const eq = (a, b, what) => (a === b ? null : `${what}: got ${a}, want ${b}`);

async function sigCheck(pubHex, message, sigHex, out) {
  const m = eq(hex(message), out.message, "message");
  if (m) return m;
  const valid = await C.verifySig(H(pubHex), H(sigHex), message);
  return eq(valid, out.valid, "valid");
}

async function checkOne(v, opts) {
  const i = v.in;
  const o = v.out;
  switch (v.op) {
    case "tag":
      return eq(hex(await C.recipientTag(H(i.join_pub))), o.tag, "tag");
    case "key_id":
      return eq(hex(await C.keyId(H(i.sign_pub))), o.key_id, "key_id");
    case "friend_code":
      return eq(await C.friendCode(H(i.sign_pub)), o.code, "code");
    case "friend_code_parse":
      return eq(C.parseFriendCode(i.text), o.symbols, "symbols");
    case "dh_sig":
      return sigCheck(i.sign_pub, C.dhSigMessage(H(i.dh_pub)), i.sig, o);
    case "http_sig": {
      const keyB64 = b64uEncode(H(i.key_id));
      const msg = await C.httpSigMessage(i.method, i.path, i.ts, i.nonce, utf8(i.body), keyB64);
      const header = `1.${keyB64}.${i.ts}.${i.nonce}.${b64uEncode(H(i.sig))}`;
      return eq(header, o.header, "header") ?? sigCheck(i.sign_pub, msg, i.sig, o);
    }
    case "ws_sig":
      return sigCheck(i.sign_pub, C.wsSigMessage(H(i.nonce), H(i.key_id)), i.sig, o);
    case "high_s": {
      const m = H(i.message);
      const r = eq(await C.verifySig(H(i.sign_pub), H(i.sig), m), true, "low form");
      return r ?? eq(await C.verifySig(H(i.sign_pub), C.highSVariant(H(i.sig)), m), o.valid, "high form");
    }
    case "hello_sig":
      return sigCheck(i.sign_pub, C.helloSigMessage(H(i.mbox), H(i.sess_pub), i.t), i.sig, o);
    case "mbox_own_sig":
      return sigCheck(i.owner_pub, C.mboxOwnMessage(H(i.mbox), i.ts, H(i.nonce)), i.sig, o);
    case "lobby_sess_sig":
      return sigCheck(i.sign_pub, C.lobbySessMessage(H(i.row_id), H(i.sess_pub)), i.sig, o);
    case "hkdf":
      return eq(hex(await C.hkdf(H(i.ikm), H(i.salt), H(i.info), i.len)), o.okm, "okm");
    case "hkdf_expand":
      return eq(hex(await C.hkdfExpand(H(i.prk), H(i.info), i.len)), o.okm, "okm");
    case "pbkdf2":
      if (opts.skipPbkdf2) return null;
      return eq(hex(await C.pbkdf2(H(i.password), H(i.salt), i.iterations, i.len)), o.dk, "dk");
    case "aad":
      return eq(hex(C.aad(i.kind, H(i.context), H(i.recipient))), o.aad, "aad");
    case "aead": {
      const aad = C.aad(i.kind, H(i.context), H(i.recipient));
      const sealed = await C.aeadSeal(H(i.key), H(i.nonce), aad, utf8(i.plaintext));
      const r = eq(hex(sealed), o.sealed, "sealed");
      if (r) return r;
      return eq(new TextDecoder().decode(await C.aeadOpen(H(i.key), aad, H(o.sealed))), i.plaintext, "open");
    }
    case "ecdh": {
      const priv = await C.importDhPriv(H(i.a_priv), H(i.a_pub));
      return eq(hex(await C.ecdh(priv, H(i.b_pub))), o.shared, "shared");
    }
    case "seal": {
      const e = { priv: await C.importDhPriv(H(i.e_priv), H(i.e_pub)), pub: H(i.e_pub) };
      const sealed = await C.seal(H(i.r_pub), i.kind, H(i.context), H(i.recipient), utf8(i.plaintext), { ephemeral: e, nonce: H(i.nonce) });
      const r = eq(hex(sealed), o.sealed, "sealed");
      if (r) return r;
      const rPriv = await C.importDhPriv(H(i.r_priv), H(i.r_pub));
      const opened = await C.open(rPriv, H(i.r_pub), i.kind, H(i.context), H(i.recipient), H(o.sealed));
      return eq(new TextDecoder().decode(opened), i.plaintext, "open");
    }
    case "friend_key": {
      const a = await C.importDhPriv(H(i.a_dh_priv), H(i.a_dh_pub));
      const b = await C.importDhPriv(H(i.b_dh_priv), H(i.b_dh_pub));
      const kA = await C.friendKey(a, H(i.b_dh_pub), H(i.a_sign_pub), H(i.b_sign_pub));
      const kB = await C.friendKey(b, H(i.a_dh_pub), H(i.b_sign_pub), H(i.a_sign_pub));
      return eq(hex(kA), o.key, "key A") ?? eq(hex(kB), o.key, "key B");
    }
    case "status": {
      const body = await C.statusBody(H(i.ck), H(i.sender_key_id), i.json, H(i.body_nonce));
      const wrap = await C.statusWrap(H(i.friend_key), H(i.sender_key_id), H(i.friend_key_id), H(i.ck), H(i.wrap_nonce));
      return eq(hex(body), o.body, "body") ?? eq(hex(wrap), o.wrap, "wrap") ?? eq(wrap.length, 60, "wrap length");
    }
    case "mailbox": {
      const P = C.mailboxInput(H(i.secret), i.port, i.password);
      const r = eq(hex(P), o.P, "P");
      if (r) return r;
      const master = opts.skipPbkdf2 ? H(o.master) : await C.pbkdf2(P, utf8("nightwatch/mailbox/v1"), 600000, 32);
      const d = await C.mailboxFromMaster(master);
      return eq(hex(master), o.master, "master") ?? eq(hex(d.mbox), o.mbox, "mbox") ?? eq(hex(d.mkey), o.mkey, "mkey");
    }
    case "gate": {
      const k = opts.skipPbkdf2 ? H(o.k_pw) : await C.gateKey(i.password, H(i.row_salt));
      const answer = await C.gateAnswer(k, H(i.nonce), H(i.guest_key_id), H(i.row_id));
      return eq(hex(k), o.k_pw, "k_pw") ?? eq(hex(answer), o.answer, "answer");
    }
    case "work": {
      const message = C.workMessage(H(i.key_id), i.day, H(i.n));
      const hash = await C.sha256(message);
      return (
        eq(hex(message), o.message, "message") ??
        eq(hex(hash), o.hash, "hash") ??
        eq(C.zeroBits(hash), o.bits, "bits") ??
        eq(await C.workBits(H(i.key_id), i.day, H(i.n)), o.bits, "workBits")
      );
    }
    case "broadcast_sig": {
      const message = B.signedBytes(H(i.id), i.text, i.issued_ms, i.expires_ms, i.level);
      return eq(hex(message), o.message, "message") ?? eq(await B.verify(H(i.pub), H(i.sig), message), o.valid, "valid");
    }
    case "broadcast_text":
      return eq(B.textOk(i.text), o.ok, "ok");
    default:
      return `unknown op ${v.op}`;
  }
}

export { b64uExact, concat };
