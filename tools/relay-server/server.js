#!/usr/bin/env node
// Nightwatch relay server: one UDP port, no state on disk, no dependencies (Node 24). DEPLOY.md says how to run it.
//
// Environment:
//   NW_RELAY_PUBKEY  the Worker's relay public key, b64u of the raw 32-byte Ed25519 key (required); two keys with a
//                    comma between them while the Worker's key changes (DEPLOY.md 1)
//   NW_RELAY_PORT    UDP port (default 9410)
//   NW_RELAY_BIND    address to bind (default 0.0.0.0)
//   NW_RELAY_STATS_S seconds between stats lines on stdout (default 60; journald keeps them)
//   NW_RELAY_LIMITS  other limits than relay.js DEFAULTS, as JSON, e.g. {"byteRate":65536,"maxPerAddr":4}
// SIGUSR1 prints a stats line at once. Logs never carry addresses, party ids or payloads: counts only.

import dgram from "node:dgram";
import { Relay, DEFAULTS } from "./relay.js";
import { importVerifier, unb64u } from "./token.js";

const pubs = (process.env.NW_RELAY_PUBKEY ?? "").split(",").map((t) => unb64u(t.trim(), 32));
if (pubs.length > 2 || pubs.some((p) => !p)) {
  console.error("NW_RELAY_PUBKEY must be the Worker's relay public key (b64u, 32 bytes; at most two, comma-separated): see DEPLOY.md");
  process.exit(2);
}
let limits = {};
try {
  limits = JSON.parse(process.env.NW_RELAY_LIMITS || "{}");
  for (const [k, v] of Object.entries(limits)) {
    if (!(k in DEFAULTS) || !Number.isFinite(v) || v <= 0) throw new Error(k);
  }
} catch (e) {
  console.error(`NW_RELAY_LIMITS must be a JSON object of positive numbers under relay.js DEFAULTS' names (${e.message}): see DEPLOY.md`);
  process.exit(2);
}
const port = Number(process.env.NW_RELAY_PORT ?? 9410);
const bind = process.env.NW_RELAY_BIND ?? "0.0.0.0";
const statsS = Math.max(5, Number(process.env.NW_RELAY_STATS_S ?? 60));

const relay = new Relay({ verifier: await Promise.all(pubs.map(importVerifier)), limits });
const sock = dgram.createSocket({ type: "udp4", recvBufferSize: 4 << 20, sendBufferSize: 4 << 20 });
const started = Date.now();
let last = relay.stats();
let sendErrors = 0;
let lastSendErrors = 0;

function statsLine() {
  const s = relay.stats();
  const d = (k) => s[k] - last[k];
  console.log(
    `stats up ${Math.round((Date.now() - started) / 1000)} s: sessions ${s.sessions} (hosts ${s.hosts}, guests ${s.guests}, ` +
      `parties ${s.parties}); last ${statsS} s: rx ${d("rx")} dgrams / ${d("rxBytes")} B, tx ${d("tx")} / ${d("txBytes")} B, ` +
      `opened ${d("opened")}, refreshed ${d("refreshed")}, expired ${d("expired")}, host replaced ${d("replacedHost")}, ` +
      `no session ${d("noSession")}, no host ${d("noHost")}, unknown peer ${d("unknownPeer")}, rate dropped ${d("rateDropped")}, ` +
      `junk ${d("junk")}, address checks ${d("cookies")}, refusals sent ${d("errSent")} / suppressed ${d("errSuppressed")}, ` +
      `send errors ${sendErrors - lastSendErrors}; refused by code (total) ${JSON.stringify(s.refused)}`,
  );
  last = s;
  lastSendErrors = sendErrors;
}

sock.on("message", (msg, rinfo) => {
  const buf = new Uint8Array(msg.buffer, msg.byteOffset, msg.length);
  relay.onDatagram(buf, rinfo.address, rinfo.port).then(
    (out) => {
      // With a callback a failed send (a firewall rule, no route, a full buffer) is counted; without one Node raises
      // it as the socket's 'error', which ends the process and with it every session.
      for (const o of out) {
        sock.send(o.buf, o.port, o.addr, (e) => {
          if (e) sendErrors++;
        });
      }
    },
    (e) => console.error(`error: ${(e && e.name) || "?"}`), // never a message: it could carry an address
  );
});
sock.on("error", (e) => {
  console.error(`socket error: ${e.code ?? "?"}`);
  process.exit(1);
});
sock.bind(port, bind, () => console.log(`nightwatch relay listening on udp ${bind}:${port}`));

setInterval(() => relay.sweep(), 5000).unref();
setInterval(statsLine, statsS * 1000).unref();
process.on("SIGUSR1", statsLine);
for (const sig of ["SIGINT", "SIGTERM"]) {
  process.on(sig, () => {
    statsLine();
    sock.close();
    process.exit(0);
  });
}
