// The owner's broadcast tool (PROTOCOL.md 12). Signs a short message with the owner's private key (a file in the home
// folder, never in the repo) and posts it to POST /v1/admin/broadcast; every launcher with online features on shows it.
//
//   npm run broadcast-keygen                                   a new key pair: private key to ~/.nightwatch-broadcast-key
//   npm run broadcast -- "text" [--hours 24] [--level warning] [--yes]
//   npm run broadcast -- --clear [--yes]
//
// The admin token (Worker secret BROADCAST_TOKEN) comes from NW_BROADCAST_TOKEN or ~/.nightwatch-broadcast-token; the key
// file from NW_BROADCAST_KEY_FILE or ~/.nightwatch-broadcast-key; the server from NW_ONLINE_SERVER (default the live one).

import { readFileSync, writeFileSync, existsSync } from "node:fs";
import { homedir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline/promises";
import { b64uEncode, b64uExact, randomBytes } from "../src/bytes.js";
import { BROADCAST_PUB, MAX_LIFE_MS, LEVELS, textOk } from "../src/broadcast.js";
import { publicOf, makeBroadcast, cleanText } from "./broadcast-sign.mjs";

const HOUR = 3_600_000;
const keyFile = process.env.NW_BROADCAST_KEY_FILE || join(homedir(), ".nightwatch-broadcast-key");
const tokenFile = join(homedir(), ".nightwatch-broadcast-token");
const server = (process.env.NW_ONLINE_SERVER || "https://api.nightwatchlauncher.com").replace(/\/+$/, "");
const args = process.argv.slice(2);

function fail(text, code = 2) {
  console.error(text);
  process.exit(code);
}

function flag(name) {
  const i = args.indexOf(name);
  if (i < 0) return false;
  args.splice(i, 1);
  return true;
}

function option(name, fallback) {
  const i = args.indexOf(name);
  if (i < 0) return fallback;
  if (i + 1 >= args.length) fail(`${name} needs a value`);
  const v = args[i + 1];
  args.splice(i, 2);
  return v;
}

if (flag("--keygen")) {
  if (existsSync(keyFile)) fail(`${keyFile} exists already; it is never overwritten. Move it away first if you really want a new key.`);
  const seed = randomBytes(32);
  writeFileSync(keyFile, b64uEncode(seed) + "\n", { flag: "wx", mode: 0o600 });
  const pub = b64uEncode(await publicOf(seed));
  console.log(`Private key written to ${keyFile} (keep it there and backed up offline; never commit or share it).`);
  console.log(`Public key: ${pub}`);
  console.log("Pin it in both places, then deploy the Worker and ship a launcher:");
  console.log("  tools/online-worker/src/broadcast.js                          BROADCAST_PUB");
  console.log("  launcher/windows/BloodborneLauncher/Core/Online/Broadcasts.cs  PinnedPublicKey");
  process.exit(0);
}

const yes = flag("--yes");
const clear = flag("--clear");
const hours = Number(option("--hours", "24"));
const level = option("--level", "info");
if (args.some((a) => a.startsWith("--"))) fail(`unknown option ${args.find((a) => a.startsWith("--"))}`);

let token = process.env.NW_BROADCAST_TOKEN || "";
if (!token && existsSync(tokenFile)) token = readFileSync(tokenFile, "utf8").trim();
if (!token) fail(`Set NW_BROADCAST_TOKEN or put the Worker's BROADCAST_TOKEN secret in ${tokenFile}.`);

let body;
if (clear) {
  if (args.length) fail("--clear takes no text");
  console.log(`Server: ${server}/v1/admin/broadcast`);
  console.log("Action: CLEAR the current broadcast (launchers hide it).");
  body = { clear: true };
} else {
  if (!Object.hasOwn(LEVELS, level)) fail("--level is info or warning");
  if (!(hours > 0 && hours * HOUR <= MAX_LIFE_MS)) fail("--hours must be above 0 and at most 336 (14 days)");
  if (!existsSync(keyFile)) fail(`No private key at ${keyFile}: run npm run broadcast-keygen first.`);
  const seed = b64uExact(readFileSync(keyFile, "utf8").trim(), 32);
  if (!seed) fail(`${keyFile} does not hold a b64u 32-byte key.`);
  const pub = b64uEncode(await publicOf(seed));
  if (pub !== BROADCAST_PUB) {
    fail(`The key file's public key (${pub}) is not the one pinned in src/broadcast.js; the Worker and the launchers would refuse it.`);
  }
  const text = cleanText(args.join(" ").replace(/\\n/g, "\n"));
  if (!textOk(text)) fail("The text breaks the rules: 1-280 characters, at most 3 lines, plain text (control and format characters are dropped).");
  body = await makeBroadcast(seed, { text, level, lifeMs: Math.round(hours * HOUR) });
  console.log(`Server: ${server}/v1/admin/broadcast`);
  console.log(`Level:  ${level}`);
  console.log(`Shown until: ${new Date(body.expires_ms).toISOString().slice(0, 16).replace("T", " ")} UTC (${hours} h)`);
  console.log("Text, exactly as players will see it:");
  console.log("  +" + "-".repeat(60));
  for (const line of text.split("\n")) console.log("  | " + line);
  console.log("  +" + "-".repeat(60));
}

if (!yes) {
  const rl = createInterface({ input: process.stdin, output: process.stdout });
  // An input that ends (no terminal, Ctrl+Z / Ctrl+D) counts as "no".
  const answer = await new Promise((resolve) => {
    rl.once("close", () => resolve(""));
    rl.question('Type "yes" to send: ').then((a) => resolve(a.trim()), () => resolve(""));
  });
  rl.close();
  if (answer !== "yes") fail("Not sent.", 1);
}

const res = await fetch(`${server}/v1/admin/broadcast`, {
  method: "POST",
  headers: { "content-type": "application/json", authorization: `Bearer ${token}` },
  body: JSON.stringify(body),
});
const answer = await res.json().catch(() => null);
if (res.status === 404) fail("404: wrong token, no BROADCAST_TOKEN on the Worker (32 characters at least), no pinned key, or an old Worker.", 1);
if (!res.ok) fail(`HTTP ${res.status} ${answer ? JSON.stringify(answer) : ""}`, 1);
console.log(clear ? `Cleared; told ${answer.sent} open launcher sockets.` : `Sent to ${answer.sent} open launcher sockets; launchers that connect later get it until it expires.`);
