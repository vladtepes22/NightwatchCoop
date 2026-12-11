// Load / abuse scenarios (friends-security.md 5) against a local `npm run dev` (wrangler dev with NW_DEV=1).
//   NW_BASE=http://127.0.0.1:8917 node scripts/load.mjs [players]
// Prints Worker requests, Durable Object calls, Hub socket frames and player-statistics writes per scenario (from
// GET /v1/dev/counters).
// Client addresses are synthetic labels sent in NW-Dev-IP (accepted only with NW_DEV=1).
// New identities bring the registration work the Worker asks for (PROTOCOL.md 1.13); for a load run start the Worker
// with a small floor (`npx wrangler dev --var NW_DEV:1 --var NW_POW_BITS:0`), or the 1000 registrations take minutes.

import { createHash } from "node:crypto";
import { b64uEncode, b64uExact, utf8, randomBytes, concat, u64be } from "../src/bytes.js";
import * as C from "../src/nwcrypto.js";

const BASE = process.env.NW_BASE || "http://127.0.0.1:8917";
const WS_BASE = BASE.replace(/^http/, "ws");
const N = Number(process.argv[2] || 1000);
const results = [];
const RUN = Date.now().toString(36); // fresh address labels per run (per-address limits are in memory)

const sum = (o) => Object.values(o || {}).reduce((a, b) => a + b, 0);
async function counters() {
  const r = await fetch(`${BASE}/v1/dev/counters`);
  return r.json();
}

async function scenario(name, fn) {
  const a = await counters();
  const t0 = Date.now();
  const extra = (await fn()) || {};
  await sleep(300);
  const b = await counters();
  const row = {
    scenario: name,
    seconds: ((Date.now() - t0) / 1000).toFixed(1),
    worker_requests: sum(b.worker) - sum(a.worker) - 1, // minus the counters read itself
    do_calls: sum(b.do_calls) - sum(a.do_calls),
    // The Hub's counters live in memory and restart from 0 when it hibernates between two reads.
    hub_frames_in: delta(a.hub.ws_in, b.hub.ws_in),
    hub_frames_out: delta(a.hub.ws_out, b.hub.ws_out),
    // Player statistics: statements writing the day / week sketches and the rows they wrote; join statistics rows.
    stat_writes: delta(a.hub.stat_writes, b.hub.stat_writes),
    stat_rows: delta(a.hub.stat_rows, b.hub.stat_rows),
    join_writes: delta(a.hub.join_writes, b.hub.join_writes),
    hub_restarted: b.hub.ws_in < a.hub.ws_in || b.hub.rpc < a.hub.rpc,
    ...extra,
  };
  results.push(row);
  console.log(JSON.stringify(row));
  return row;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const delta = (before, after) => (after >= before ? after - before : after);

async function pool(items, conc, fn) {
  const out = new Array(items.length);
  let i = 0;
  await Promise.all(
    Array.from({ length: Math.min(conc, items.length) }, async () => {
      while (i < items.length) {
        const k = i++;
        out[k] = await fn(items[k], k);
      }
    }),
  );
  return out;
}

const tally = (statuses) => statuses.reduce((m, s) => ((m[s] = (m[s] || 0) + 1), m), {});

// ---------------- client pieces ----------------

async function identity(ip) {
  const sign = await C.generateSignPair();
  const dh = await C.generateDhPair();
  const keyId = await C.keyId(sign.pub);
  return { sign, dh, keyId, key: b64uEncode(keyId), ip, dhSig: await C.sign(sign.priv, C.dhSigMessage(dh.pub)) };
}

async function signed(id, path, body) {
  const bytes = utf8(JSON.stringify(body));
  const ts = String(Date.now());
  const nonce = b64uEncode(randomBytes(16));
  const sig = await C.sign(id.sign.priv, await C.httpSigMessage("POST", path, ts, nonce, bytes, id.key));
  const r = await fetch(BASE + path, {
    method: "POST",
    headers: {
      "content-type": "application/json",
      "NW-Dev-IP": id.ip,
      "NW-Sig": `1.${id.key}.${ts}.${nonce}.${b64uEncode(sig)}`,
      "NW-Pub": b64uEncode(id.sign.pub),
    },
    body: bytes,
  });
  return { status: r.status, json: await r.json().catch(() => null) };
}

// Register the way a launcher does: without work first, then with what the refusal names.
async function register(id) {
  const body = { dh_pub: b64uEncode(id.dh.pub), dh_sig: b64uEncode(id.dhSig) };
  let r = await signed(id, "/v1/id/register", body);
  for (let round = 0; round < 3 && r.status === 428 && r.json?.pow; round++) {
    const { bits, day } = r.json.pow;
    let n;
    for (let i = 0; ; i++) {
      n = u64be(i);
      if (C.zeroBits(createHash("sha256").update(C.workMessage(id.keyId, day, n)).digest()) >= bits) break;
    }
    r = await signed(id, "/v1/id/register", { ...body, pow: { day, n: b64uEncode(n) } });
  }
  return r;
}

async function post(path, body, ip) {
  const r = await fetch(BASE + path, {
    method: "POST",
    headers: { "content-type": "application/json", "NW-Dev-IP": ip },
    body: typeof body === "string" ? body : JSON.stringify(body),
  });
  await r.arrayBuffer();
  return r.status;
}

function openSocket(path, ip, headers = {}) {
  return new Promise((resolve) => {
    const ws = new WebSocket(WS_BASE + path, { headers: { "NW-Dev-IP": ip, ...headers } });
    const s = { ws, frames: [], counts: {}, open: false, closed: null, onFrame: null };
    ws.onopen = () => {
      s.open = true;
    };
    ws.onmessage = (e) => {
      const m = JSON.parse(e.data);
      s.counts[m.type] = (s.counts[m.type] || 0) + 1;
      if (m.type === "challenge") return resolve(Object.assign(s, { nonce: m.nonce }));
      if (s.onFrame) s.onFrame(m);
    };
    ws.onclose = (e) => {
      s.closed = e.code;
      resolve(s);
    };
    ws.onerror = () => {};
  });
}

function waitFor(s, type, ms = 5000) {
  return new Promise((resolve) => {
    const t = setTimeout(() => resolve(null), ms);
    s.onFrame = (m) => {
      if (m.type === type || m.type === "error") {
        clearTimeout(t);
        s.onFrame = null;
        resolve(m);
      }
    };
  });
}

async function presence(id, ip = id.ip) {
  const s = await openSocket("/v1/ws/presence", ip);
  if (!s.nonce) return s;
  const sig = await C.sign(id.sign.priv, C.wsSigMessage(b64uExact(s.nonce, 32), id.keyId));
  const ready = waitFor(s, "ready");
  s.ws.send(JSON.stringify({ type: "auth", key_id: id.key, sig: b64uEncode(sig) }));
  s.ready = await ready;
  return s;
}

function statusFrame(friends) {
  const wraps = concat(...friends.map((f) => concat(f.keyId, randomBytes(60))));
  return JSON.stringify({ type: "status", body: b64uEncode(randomBytes(120)), wraps: b64uEncode(wraps) });
}

async function lobbyRow(id) {
  const rowId = randomBytes(16);
  const sess = await C.generateDhPair();
  return {
    row_id: b64uEncode(rowId), route: "internet", pw: false, players: 1, max: 4, build: "nightwatch-coop-load", mods: "Vanilla",
    rand: false, rules: [1], area: 1, phase: 0, ng: 0, sess_pub: b64uEncode(sess.pub),
    sess_sig: b64uEncode(await C.sign(id.sign.priv, C.lobbySessMessage(rowId, sess.pub))),
  };
}

// ---------------- scenarios ----------------

const ids = [];
const ipOf = (i) => `${RUN}-load-ip-${Math.floor(i / 5)}`;

await scenario(`register ${N} identities (5 per address)`, async () => {
  for (let i = 0; i < N; i++) ids.push(await identity(ipOf(i)));
  const st = await pool(ids, 50, register);
  return { answers: tally(st.map((r) => r.status)) };
});

const FRIENDS_EACH = 3; // i -> i+1..i+3: 6 friends per identity
await scenario(`friend graph: ${N * FRIENDS_EACH} requests + accepts`, async () => {
  const pairs = [];
  for (let i = 0; i < N; i++) for (let k = 1; k <= FRIENDS_EACH; k++) pairs.push([i, (i + k) % N]);
  const note = () => b64uEncode(randomBytes(60));
  const r1 = await pool(pairs, 50, ([a, b]) => signed(ids[a], "/v1/friends/request", { to: ids[b].key, note: note() }));
  const r2 = await pool(pairs, 50, ([a, b]) => signed(ids[b], "/v1/friends/accept", { from: ids[a].key, note: note() }));
  return { answers: tally([...r1, ...r2].map((r) => r.status)) };
});

const friendsOf = (i) => {
  const out = [];
  for (let k = 1; k <= FRIENDS_EACH; k++) out.push(ids[(i + k) % N], ids[(i - k + N) % N]);
  return out;
};

let socks = [];
await scenario(`${N} presence sockets open and authenticate`, async () => {
  socks = await pool(ids, 50, (id) => presence(id));
  return { ready: socks.filter((s) => s.ready?.type === "ready").length };
});

await scenario(`${N} initial statuses (6 wraps each)`, async () => {
  socks.forEach((s, i) => s.ws.send(statusFrame(friendsOf(i))));
  await sleep(3000);
  return { status_frames_received: socks.reduce((a, s) => a + (s.counts.status || 0), 0) };
});

await scenario(`${N} status changes spread over 60 s (one per socket)`, async () => {
  const before = socks.reduce((a, s) => a + (s.counts.status || 0), 0);
  await Promise.all(
    socks.map(async (s, i) => {
      await sleep(Math.random() * 60_000);
      s.ws.send(statusFrame(friendsOf(i)));
    }),
  );
  await sleep(2000);
  return { status_frames_received: socks.reduce((a, s) => a + (s.counts.status || 0), 0) - before };
});

await scenario("keep-alive: 1000 app pings (auto-response, no wake)", async () => {
  for (let i = 0; i < 1000; i++) socks[i % socks.length].ws.send('{"type":"ping"}');
  await sleep(2000);
  return { pongs: socks.reduce((a, s) => a + (s.counts.pong || 0), 0) };
});

await scenario(`close ${N} sockets`, async () => {
  for (const s of socks) s.ws.close();
  await sleep(3000);
});

await scenario(`${N} players reconnect the same day (statistics already counted)`, async () => {
  const again = await pool(ids, 50, (id) => presence(id));
  const ready = again.filter((s) => s.ready?.type === "ready").length;
  for (const s of again) s.ws.close();
  await sleep(3000);
  return { ready };
});

await scenario("5000 junk requests from one address", async () => {
  const st = await pool(Array.from({ length: 5000 }), 100, () => post("/v1/mbox/put", "{", `${RUN}-flood-ip-1`));
  return { answers: tally(st) };
});

await scenario("1000 valid mailbox puts from one address", async () => {
  const mbox = b64uEncode(randomBytes(16));
  const st = await pool(Array.from({ length: 1000 }), 100, () => post("/v1/mbox/put", { mbox, to: "host", blob: b64uEncode(randomBytes(64)) }, `${RUN}-flood-ip-2`));
  return { answers: tally(st) };
});

await scenario("3000 mailbox writes to one mailbox from 3000 addresses", async () => {
  const mbox = b64uEncode(randomBytes(16));
  const st = await pool(Array.from({ length: 3000 }), 100, (_, i) => post("/v1/mbox/put", { mbox, to: "host", blob: b64uEncode(randomBytes(64)) }, `${RUN}-mflood-${i}`));
  return { answers: tally(st) };
});

await scenario("1000 join statistics from 1000 addresses (counted in memory)", async () => {
  const outcomes = ["direct", "ipv6", "member_relay", "relay", "vpn", "failed", "refused"];
  const st = await pool(Array.from({ length: 1000 }), 50, (_, i) => post("/v1/stats/join", { outcome: outcomes[i % 6] }, `${RUN}-jstat-${i}`));
  return { answers: tally(st) };
});

await scenario("mailbox flood from 3000 addresses while its owner refreshes the hello every 5 s", async () => {
  const host = ids[2];
  const mbox = randomBytes(16);
  const s = await openSocket("/v1/ws/mbox", `${RUN}-own-host`, { "NW-Mbox": b64uEncode(mbox) });
  const sig = await C.sign(host.sign.priv, C.wsSigMessage(b64uExact(s.nonce, 32), host.keyId));
  const ready = waitFor(s, "ready");
  s.ws.send(JSON.stringify({ type: "auth", key_id: host.key, sig: b64uEncode(sig), sign_pub: b64uEncode(host.sign.pub) }));
  await ready;
  let helloOk = 0;
  let helloRefused = 0;
  s.onFrame = (m) => {
    if (m.type === "hello_ok") helloOk++;
    else if (m.type === "error" && m.ref === "hello") helloRefused++;
  };
  let flooding = true;
  const refresher = (async () => {
    while (flooding) {
      s.ws.send(JSON.stringify({ type: "hello", blob: b64uEncode(randomBytes(300)) }));
      await sleep(5000); // 12x the launcher's real rate (every 60 s), within the owner's 12 a minute
    }
  })();
  const st = await pool(Array.from({ length: 3000 }), 100, (_, i) =>
    post("/v1/mbox/put", { mbox: b64uEncode(mbox), to: b64uEncode(randomBytes(16)), blob: b64uEncode(randomBytes(64)) }, `${RUN}-oflood-${i}`),
  );
  flooding = false;
  await refresher;
  await sleep(500);
  s.ws.close();
  return { answers: tally(st), owner_hello_ok: helloOk, owner_hello_refused: helloRefused };
});

await scenario("200 sockets from one IPv6 /64 (200 interface ids)", async () => {
  const ss = await pool(Array.from({ length: 200 }), 20, (_, i) => openSocket("/v1/ws/presence", `2001:db8:5:1:${(i + 1).toString(16)}::1`));
  const accepted = ss.filter((s) => s.nonce).length;
  for (const s of ss) s.ws.close();
  await sleep(1000);
  return { accepted, refused: 200 - accepted };
});

await scenario("100 new identities from one IPv6 /56 (100 /64s)", async () => {
  const fresh = [];
  for (let i = 0; i < 100; i++) fresh.push(await identity(`2001:db8:6:${(0x100 + i).toString(16)}::1`));
  const st = await pool(fresh, 20, register);
  return { answers: tally(st.map((r) => r.status)) };
});

await scenario("200 sockets from one address", async () => {
  const ss = await pool(Array.from({ length: 200 }), 20, () => openSocket("/v1/ws/presence", `${RUN}-sock-flood-1`));
  const accepted = ss.filter((s) => s.nonce).length;
  for (const s of ss) s.ws.close();
  await sleep(1000);
  return { accepted, refused: 200 - accepted };
});

await scenario("lobby flood: 100 identities on one address", async () => {
  const ss = await pool(ids.slice(0, 100), 10, (id) => presence(id, `${RUN}-lobby-flood-1`));
  const authed = ss.filter((s) => s.ready?.type === "ready");
  const answers = await pool(authed, 10, async (s, i) => {
    const w = waitFor(s, "lobby_ok");
    s.ws.send(JSON.stringify({ type: "lobby_set", row: await lobbyRow(ids[ss.indexOf(s)]) }));
    const m = await w;
    return m?.type === "lobby_ok" ? "row" : m?.code ?? "none";
  });
  for (const s of ss) s.ws.close();
  await sleep(1000);
  return { sockets: authed.length, rows: tally(answers) };
});

await scenario(`lobby cap: ${Math.min(N, 600)} hosts on their own addresses`, async () => {
  const hosts = ids.slice(0, Math.min(N, 600));
  const ss = await pool(hosts, 50, (id, i) => presence(id, `${RUN}-lobby-host-${i}`));
  const answers = await pool(ss, 50, async (s, i) => {
    const w = waitFor(s, "lobby_ok");
    s.ws.send(JSON.stringify({ type: "lobby_set", row: await lobbyRow(hosts[i]) }));
    const m = await w;
    return m?.type === "lobby_ok" ? "row" : m?.code ?? "none";
  });
  const list = await (await fetch(`${BASE}/v1/lobby`, { headers: { "NW-Dev-IP": `${RUN}-lobby-reader` } })).text();
  socks = ss;
  return { rows: tally(answers), list_bytes: list.length };
});

await scenario("lobby list read 100 times (served from the cache)", async () => {
  const st = await pool(Array.from({ length: 100 }), 10, async (_, i) => {
    const r = await fetch(`${BASE}/v1/lobby`, { headers: { "NW-Dev-IP": `${RUN}-lobby-reader-${i % 10}` } });
    await r.arrayBuffer();
    return r.status;
  });
  for (const s of socks) s.ws.close();
  return { answers: tally(st) };
});

await scenario("one join through a mailbox (host socket, guest polls 2 s for 30 s)", async () => {
  const host = ids[0];
  const guest = ids[1];
  const mbox = randomBytes(16);
  const tag = randomBytes(16);
  const s = await openSocket("/v1/ws/mbox", `${RUN}-join-host`, { "NW-Mbox": b64uEncode(mbox) });
  const sig = await C.sign(host.sign.priv, C.wsSigMessage(b64uExact(s.nonce, 32), host.keyId));
  const ready = waitFor(s, "ready");
  s.ws.send(JSON.stringify({ type: "auth", key_id: host.key, sig: b64uEncode(sig), sign_pub: b64uEncode(host.sign.pub) }));
  await ready;
  const helloOk = waitFor(s, "hello_ok");
  s.ws.send(JSON.stringify({ type: "hello", blob: b64uEncode(randomBytes(300)) }));
  await helloOk;
  let got = 0;
  s.onFrame = (m) => {
    if (m.type === "blob") {
      got++;
      s.ws.send(JSON.stringify({ type: "put", to: b64uEncode(tag), blob: b64uEncode(randomBytes(200)) }));
    }
  };
  const slot = b64uEncode(randomBytes(16));
  for (let t = 0; t < 15; t++) {
    await post("/v1/mbox/fetch", { mbox: b64uEncode(mbox), tag: b64uEncode(tag) }, `${RUN}-join-guest`);
    if (t % 10 === 0) await post("/v1/mbox/put", { mbox: b64uEncode(mbox), to: "host", blob: b64uEncode(randomBytes(400)), slot }, `${RUN}-join-guest`);
    await sleep(2000);
  }
  await post("/v1/stats/join", { outcome: "direct" }, `${RUN}-join-guest`);
  s.ws.close();
  return { host_received: got, guest_identity: guest.key.length > 0 };
});

console.log("\nSUMMARY");
for (const r of results) console.log(JSON.stringify(r));
