#!/usr/bin/env node
// Nightwatch relay server: one UDP port, no state on disk, no dependencies (Node 24). DEPLOY.md says how to run it.
//
// Environment:
//   NW_RELAY_PUBKEY  the Worker's relay public key, b64u of the raw 32-byte Ed25519 key (required)
//   NW_RELAY_PORT    UDP port (default 9410)
//   NW_RELAY_BIND    address to bind (default 0.0.0.0)
//   NW_RELAY_STATS_S seconds between stats lines on stdout (default 60; journald keeps them)
// SIGUSR1 prints a stats line at once. Logs never carry addresses, party ids or payloads: counts only.

import dgram from "node:dgram";
import { Relay } from "./relay.js";
import { importVerifier, unb64u } from "./token.js";

const pub = unb64u(process.env.NW_RELAY_PUBKEY ?? "", 32);
if (!pub) {
  console.error("NW_RELAY_PUBKEY must be the Worker's relay public key (b64u, 32 bytes): see DEPLOY.md");
  process.exit(2);
}
const port = Number(process.env.NW_RELAY_PORT ?? 9410);
const bind = process.env.NW_RELAY_BIND ?? "0.0.0.0";
const statsS = Math.max(5, Number(process.env.NW_RELAY_STATS_S ?? 60));

const relay = new Relay({ verifier: await importVerifier(pub) });
const sock = dgram.createSocket({ type: "udp4", recvBufferSize: 4 << 20, sendBufferSize: 4 << 20 });
const started = Date.now();
let last = relay.stats();

function statsLine() {
  const s = relay.stats();
  const d = (k) => s[k] - last[k];
  console.log(
    `stats up ${Math.round((Date.now() - started) / 1000)} s: sessions ${s.sessions} (hosts ${s.hosts}, guests ${s.guests}, ` +
      `parties ${s.parties}); last ${statsS} s: rx ${d("rx")} dgrams / ${d("rxBytes")} B, tx ${d("tx")} / ${d("txBytes")} B, ` +
      `opened ${d("opened")}, refreshed ${d("refreshed")}, expired ${d("expired")}, host replaced ${d("replacedHost")}, ` +
      `no session ${d("noSession")}, no host ${d("noHost")}, unknown peer ${d("unknownPeer")}, rate dropped ${d("rateDropped")}, ` +
      `junk ${d("junk")}, refusals sent ${d("errSent")} / suppressed ${d("errSuppressed")}; refused by code (total) ${JSON.stringify(s.refused)}`,
  );
  last = s;
}

sock.on("message", (msg, rinfo) => {
  const buf = new Uint8Array(msg.buffer, msg.byteOffset, msg.length);
  relay.onDatagram(buf, rinfo.address, rinfo.port).then(
    (out) => {
      for (const o of out) sock.send(o.buf, o.port, o.addr);
    },
    (e) => console.error(`error: ${e && e.message}`),
  );
});
sock.on("error", (e) => {
  console.error(`socket error: ${e.message}`);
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
