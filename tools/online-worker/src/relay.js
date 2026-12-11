// Relay tokens (PROTOCOL.md 11): the relay of last resort (tools/relay-server) admits a session only with a token this
// Worker signed. The token format and its code are shared with the relay (../../relay-server/token.js).
//
// On / off and where: Worker variable RELAY_ADDRS ("name:port", comma-separated, at most 4) and secret RELAY_KEY (the
// b64u 32-byte Ed25519 seed, `npm run keygen` in tools/relay-server). Until both are set, every token request answers
// {"relay": null} and launchers behave as without a relay; no Durable Object is called for that answer.

import { b64uEncode } from "./bytes.js";
import { partyId, mintToken, importSigner, unb64u, ROLE_HOST, ROLE_GUEST, TOKEN_TTL_MS } from "../../relay-server/token.js";

export const RELAY_MAX_ADDRS = 4;
const ADDR_RE = /^[A-Za-z0-9](?:[A-Za-z0-9.-]{0,251}[A-Za-z0-9])?:([1-9][0-9]{0,4})$/;

let cached = { key: null, signer: null };

// {addrs, signer} or null (relay off). A malformed variable counts as off.
export async function relayConfig(env) {
  const text = typeof env.RELAY_ADDRS === "string" ? env.RELAY_ADDRS : "";
  const addrs = text
    .split(",")
    .map((s) => s.trim())
    .filter((s) => s.length > 0);
  if (addrs.length === 0 || addrs.length > RELAY_MAX_ADDRS) return null;
  for (const a of addrs) {
    const m = ADDR_RE.exec(a);
    if (!m || Number(m[1]) > 65535) return null;
  }
  const keyText = typeof env.RELAY_KEY === "string" ? env.RELAY_KEY.trim() : "";
  if (cached.key !== keyText) {
    const seed = unb64u(keyText, 32);
    cached = { key: keyText, signer: seed ? await importSigner(seed) : null };
  }
  return cached.signer ? { addrs, signer: cached.signer } : null;
}

// The answer of POST /v1/relay/host and /v1/relay/guest once the caller may have the token.
export async function relayAnswer(cfg, host, mbox, now = Date.now()) {
  const exp = now + TOKEN_TTL_MS;
  const token = await mintToken(cfg.signer, host ? ROLE_HOST : ROLE_GUEST, await partyId(mbox), exp);
  return { relay: { addrs: cfg.addrs, token: b64uEncode(token), exp } };
}
