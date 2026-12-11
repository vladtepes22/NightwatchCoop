// Client address keys (PROTOCOL 4, "Addresses"). Never stored, never logged: map keys in memory and rate-limit keys only.
//
// One IPv6 customer usually holds a whole /64 (often a /56 or more), so a full IPv6 address would give one attacker
// unlimited "addresses". IPv6 is grouped instead:
// - rate: the /64, for request rate limits and per-address caps (sockets, lobby rows, asks, join statistics);
// - src:  the /56, for new identities and for the per-source shares of one target (a mailbox, a host's asks, a gate).
// IPv4 (and IPv4-mapped IPv6) uses the address for both. Anything else (tests, "local") is used as given.

const hex = (n) => n.toString(16);
const V4 = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/;

function parseV4(text) {
  const m = V4.exec(text);
  if (!m) return null;
  const b = m.slice(1).map(Number);
  return b.every((x) => x <= 255) ? b : null;
}

// 8 groups of 16 bits, or null.
export function parseV6(text) {
  if (typeof text !== "string" || text.length > 45 || !text.includes(":")) return null;
  let s = text.toLowerCase();
  const lastColon = s.lastIndexOf(":");
  if (s.slice(lastColon + 1).includes(".")) {
    // an embedded IPv4 tail ("::ffff:1.2.3.4") becomes two groups
    const v4 = parseV4(s.slice(lastColon + 1));
    if (!v4) return null;
    s = `${s.slice(0, lastColon + 1)}${hex((v4[0] << 8) | v4[1])}:${hex((v4[2] << 8) | v4[3])}`;
  }
  const halves = s.split("::");
  if (halves.length > 2) return null;
  const group = (part) => (part === "" ? [] : part.split(":"));
  const head = group(halves[0]);
  const rest = halves.length === 2 ? group(halves[1]) : [];
  const fill = 8 - head.length - rest.length;
  if (halves.length === 2 ? fill < 1 : fill !== 0) return null;
  const words = [];
  for (const p of head) words.push(p);
  for (let i = 0; i < (halves.length === 2 ? fill : 0); i++) words.push("0");
  for (const p of rest) words.push(p);
  const out = [];
  for (const w of words) {
    if (!/^[0-9a-f]{1,4}$/.test(w)) return null;
    out.push(parseInt(w, 16));
  }
  return out.length === 8 ? out : null;
}

// Loopback (local `wrangler dev` runs: every launcher of an e2e test on one PC) never reaches production, where
// cf-connecting-ip is the client's public address. Such a client gets a fresh source per request, so local tests meet
// only the per-target totals, not the per-source shares.
export function isLoopback(ip) {
  if (ip === "local" || ip === "::1") return true;
  const v4 = parseV4(ip);
  if (v4) return v4[0] === 127;
  const g = parseV6(ip);
  return !!g && g.slice(0, 5).every((x) => x === 0) && g[5] === 0xffff && g[6] >> 8 === 127;
}

export function addrKeys(ip) {
  if (parseV4(ip)) return { rate: ip, src: ip };
  const g = parseV6(ip);
  if (!g) return { rate: ip, src: ip };
  if (g[0] === 0 && g[1] === 0 && g[2] === 0 && g[3] === 0 && g[4] === 0 && g[5] === 0xffff) {
    const v4 = `${g[6] >> 8}.${g[6] & 255}.${g[7] >> 8}.${g[7] & 255}`;
    return { rate: v4, src: v4 };
  }
  return {
    rate: `${hex(g[0])}:${hex(g[1])}:${hex(g[2])}:${hex(g[3])}::/64`,
    src: `${hex(g[0])}:${hex(g[1])}:${hex(g[2])}:${hex(g[3] & 0xff00)}::/56`,
  };
}
