// Signing side of the owner's broadcasts (PROTOCOL.md 12), WebCrypto only so the tests run it in workerd and the send tool
// (scripts/broadcast.mjs) in Node. The Worker itself only verifies (src/broadcast.js).

import { b64uEncode, concat, randomBytes } from "../src/bytes.js";
import { signedBytes, textOk, MAX_LIFE_MS } from "../src/broadcast.js";

// PKCS#8 prefix of a raw 32-byte Ed25519 seed (RFC 8410).
const PKCS8_PREFIX = Uint8Array.from([0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20]);

export async function importSigner(seed) {
  return crypto.subtle.importKey("pkcs8", concat(PKCS8_PREFIX, seed), { name: "Ed25519" }, true, ["sign"]);
}

// The 32-byte public key of a seed.
export async function publicOf(seed) {
  const jwk = await crypto.subtle.exportKey("jwk", await importSigner(seed));
  const bin = atob(jwk.x.replace(/-/g, "+").replace(/_/g, "/") + "==".slice(0, (4 - (jwk.x.length % 4)) % 4));
  return Uint8Array.from(bin, (c) => c.charCodeAt(0));
}

export async function sign(seed, message) {
  return new Uint8Array(await crypto.subtle.sign({ name: "Ed25519" }, await importSigner(seed), message));
}

// The tool's text cleaning before signing: CR LF / CR -> LF, tabs -> a space, other control and format characters
// dropped, each line trimmed of spaces, empty lines at both ends dropped. The result still has to pass textOk.
export function cleanText(text) {
  const lines = String(text)
    .replace(/\r\n?/g, "\n")
    .replace(/\t/g, " ")
    .replace(/[\u0000-\u0009\u000b-\u001f\u007f-\u009f\u2028\u2029\p{Cf}\p{Co}\p{Cs}]/gu, "")
    .split("\n")
    .map((l) => l.replace(/^ +| +$/g, ""));
  while (lines.length && lines[0] === "") lines.shift();
  while (lines.length && lines[lines.length - 1] === "") lines.pop();
  return lines.join("\n");
}

// A signed broadcast in wire form. Throws when the text or the lifetime breaks the rules.
export async function makeBroadcast(seed, { text, level = "info", issuedMs = Date.now(), lifeMs = 24 * 3_600_000, id = randomBytes(16) }) {
  if (!textOk(text)) throw new Error("text breaks the rules: 1-280 characters, at most 3 lines, plain text");
  if (!(lifeMs > 0 && lifeMs <= MAX_LIFE_MS)) throw new Error("lifetime must be above 0 and at most 14 days");
  const expiresMs = issuedMs + lifeMs;
  const sig = await sign(seed, signedBytes(id, text, issuedMs, expiresMs, level));
  return { id: b64uEncode(id), text, issued_ms: issuedMs, expires_ms: expiresMs, level, sig: b64uEncode(sig) };
}
