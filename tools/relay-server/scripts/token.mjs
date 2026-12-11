// Test aid: mint a relay token offline, as the Worker would (headless co-op rows, local relays).
//   node scripts/token.mjs <seed b64u> host|guest <party: 32 hex> [ttl s]
// Prints the token (b64u). With seed "pub" prints the public key of the seed in NW_RELAY_SEED instead.
import { b64u, unb64u, mintToken, importSigner, publicOf, ROLE_HOST, ROLE_GUEST } from "../token.js";

const [seedText, role, partyHex, ttl] = process.argv.slice(2);
if (seedText === "pub") {
  console.log(b64u(await publicOf(unb64u(process.env.NW_RELAY_SEED ?? "", 32))));
  process.exit(0);
}
const seed = unb64u(seedText ?? "", 32);
if (!seed || (role !== "host" && role !== "guest") || !/^[0-9a-f]{32}$/.test(partyHex ?? "")) {
  console.error("usage: node scripts/token.mjs <seed b64u> host|guest <party 32 hex> [ttl s]");
  process.exit(2);
}
const party = Uint8Array.from(partyHex.match(/../g), (h) => parseInt(h, 16));
const exp = Date.now() + 1000 * Number(ttl ?? 1200);
console.log(b64u(await mintToken(await importSigner(seed), role === "host" ? ROLE_HOST : ROLE_GUEST, party, exp)));
