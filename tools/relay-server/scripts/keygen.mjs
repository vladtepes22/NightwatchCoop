// A new relay signing pair (DEPLOY.md). Prints the Worker secret (RELAY_KEY: the private seed) and the relay's
// NW_RELAY_PUBKEY. Run on a trusted PC; paste the seed straight into `wrangler secret put RELAY_KEY` and keep no copy.
import { b64u, publicOf } from "../token.js";

const seed = crypto.getRandomValues(new Uint8Array(32));
console.log(`RELAY_KEY (Worker secret, private):  ${b64u(seed)}`);
console.log(`NW_RELAY_PUBKEY (relay server, public): ${b64u(await publicOf(seed))}`);
