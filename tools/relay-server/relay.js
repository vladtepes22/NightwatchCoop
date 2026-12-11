// The relay's state machine, without a socket (server.js owns the socket; test/relay.test.js drives this directly).
//
// It forwards opaque datagrams between the host session and the guest sessions of one party id. It never sees game
// traffic or names: host and guest seal everything end to end (engine gpu/shim/net/party_srelay.h). It sees who talks
// to whom and how much. Nothing is written to disk.
//
// Wire, every frame starts with 0xf9 (the party port's other magics: 0xfa link / discovery, 0xfb host relay, 0xfc member
// relay, 0xfe probes, 0xff game):
//   client -> relay
//     [f9 'O'][token 90]([cookie 8])    open or refresh this source's session (92 bytes, or 100 with the cookie)
//     [f9 'K' 0 0]                      keepalive (4 bytes)
//     [f9 'D'][peer u32][payload]       data: a guest puts its own id (always to its host); the host names the guest
//   relay -> client
//     [f9 'c'][cookie 8]                the address check: an open without the cookie of its source (or with an old
//                                       one) gets the cookie and is sent again with it; no session, no token check and
//                                       nothing forwarded to an address before it has shown that it receives there
//     [f9 'o'][peer u32][flags u8]      session open; peer = the guest's id (0 for the host); flags bit 0: a host is there
//     [f9 'k'][flags u8]                keepalive answer
//     [f9 'd'][peer u32][addr 4][port 2][payload]   to the host: from guest `peer`, seen at addr:port (network order)
//     [f9 'd'][0 u32][payload]                      to a guest: from its host
//     [f9 'x'][code u8]([peer u32])     refusal (codes below); peer only with unknown_peer
// No answer is ever larger than the datagram it answers, and nothing but a cookie or a short refusal goes to a source
// that has not shown a valid token (no amplification). Cookies and refusals are rate-limited per address, refusals in
// all too. Sessions exist only for sources that answered the address check, so a forged source address can neither
// point the relay at a third party nor replace or use up another player's sessions.

import { createHmac, randomBytes, timingSafeEqual } from "node:crypto";
import { TOKEN_LEN, ROLE_HOST, ROLE_GUEST, verifyToken } from "./token.js";

export const MAGIC = 0xf9;
export const COOKIE_LEN = 8;
const COOKIE_EPOCH_MS = 64_000; // a cookie is good for its 64 s and the next
export const ERR = { bad_token: 1, expired: 2, no_session: 3, no_host: 4, full: 5, rate: 6, unknown_peer: 7 };

export const DEFAULTS = {
  maxSessions: 4096, // in all
  maxPerAddr: 8, // sessions from one IPv4 address (CGNAT neighbours share one)
  maxGuests: 8, // guests per party (the game's party is 4 at most)
  maxGuestsPerAddr: 3, // ... of them from one IPv4 address (one holder of a guest token cannot take every seat)
  idleMs: 60_000, // a session not heard for this long is gone (clients send a keepalive every ~20 s)
  frameRate: 500, // datagrams per second per session (bursts twice that)
  byteRate: 256 * 1024, // bytes per second per session
  openRatePerAddr: 4, // token checks per address per second
  openRateGlobal: 1000,
  errRatePerAddr: 2, // refusals per address per second
  errRateGlobal: 500,
  maxPayload: 9400, // the game's largest datagram (9232) plus the end-to-end seal
};

class Bucket {
  constructor(rate, now) {
    this.rate = rate;
    this.burst = 2 * rate;
    this.tokens = this.burst;
    this.at = now;
  }
  take(n, now) {
    if (now > this.at) {
      this.tokens = Math.min(this.burst, this.tokens + ((now - this.at) / 1000) * this.rate);
      this.at = now;
    }
    if (this.tokens < n) return false;
    this.tokens -= n;
    return true;
  }
}

const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");

function ipBytes(addr) {
  const p = addr.split(".").map(Number);
  return p.length === 4 && p.every((x) => Number.isInteger(x) && x >= 0 && x <= 255) ? Uint8Array.from(p) : null;
}

export class Relay {
  // `verifier`: the Worker's relay public key, or several (a new key beside the old one while tokens of both live).
  constructor({ verifier, now = () => Date.now(), limits = {}, randomU32, cookieSecret } = {}) {
    this.verifiers = Array.isArray(verifier) ? verifier : [verifier];
    this.cookieSecret = cookieSecret ?? randomBytes(32);
    this.now = now;
    this.L = { ...DEFAULTS, ...limits };
    this.randomU32 = randomU32 ?? (() => crypto.getRandomValues(new Uint32Array(1))[0]);
    this.bySrc = new Map(); // "addr:port" -> session
    this.parties = new Map(); // party hex -> {host, guests: Map<peer, session>}
    this.perAddr = new Map(); // addr -> session count
    this.addrBuckets = new Map(); // addr -> {open, err}
    this.openGlobal = new Bucket(this.L.openRateGlobal, now());
    this.errGlobal = new Bucket(this.L.errRateGlobal, now());
    this.c = {
      rx: 0, rxBytes: 0, tx: 0, txBytes: 0, opened: 0, refreshed: 0, replacedHost: 0, refused: {}, expired: 0,
      noSession: 0, noHost: 0, unknownPeer: 0, rateDropped: 0, junk: 0, errSent: 0, errSuppressed: 0, cookies: 0,
    };
  }

  // The address check's cookie for a source: a keyed hash of its address, port and the time slice, nothing stored.
  cookie(ip, port, epoch) {
    const m = new Uint8Array(10);
    const v = new DataView(m.buffer);
    v.setUint32(0, epoch >>> 0);
    m.set(ip, 4);
    v.setUint16(8, port);
    return createHmac("sha256", this.cookieSecret).update(m).digest().subarray(0, COOKIE_LEN);
  }

  cookieOk(got, ip, port, now) {
    const e = Math.floor(now / COOKIE_EPOCH_MS);
    return timingSafeEqual(got, this.cookie(ip, port, e)) || timingSafeEqual(got, this.cookie(ip, port, e - 1));
  }

  async verify(token, now) {
    let r = { error: "bad_token" };
    for (const v of this.verifiers) {
      r = await verifyToken(v, token, now);
      if (!r.error || r.error === "expired") break; // expiry is checked before the signature: the same for every key
    }
    return r;
  }

  // One datagram from addr:port (a dotted IPv4 string, a port number). Returns the datagrams to send.
  async onDatagram(buf, addr, port) {
    const now = this.now();
    this.c.rx++;
    this.c.rxBytes += buf.length;
    const out = [];
    if (buf.length < 2 || buf[0] !== MAGIC) {
      this.c.junk++;
      return out;
    }
    const src = `${addr}:${port}`;
    switch (buf[1]) {
      case 0x4f /* O */:
        await this.open(buf, addr, port, src, now, out);
        break;
      case 0x4b /* K */: {
        if (buf.length !== 4) {
          this.c.junk++;
          break;
        }
        const s = this.bySrc.get(src);
        if (!s) {
          this.c.noSession++;
          this.refuse(out, addr, port, ERR.no_session, now);
          break;
        }
        s.last = now;
        this.send(out, Uint8Array.from([MAGIC, 0x6b, this.flags(s)]), addr, port);
        break;
      }
      case 0x44 /* D */:
        this.data(buf, addr, port, src, now, out);
        break;
      default:
        this.c.junk++;
    }
    return out;
  }

  flags(s) {
    const p = this.parties.get(s.party);
    return p && p.host ? 1 : 0;
  }

  send(out, buf, addr, port) {
    this.c.tx++;
    this.c.txBytes += buf.length;
    out.push({ buf, addr, port });
  }

  addrBucket(addr, now) {
    let b = this.addrBuckets.get(addr);
    if (!b) {
      if (this.addrBuckets.size > 65536) this.addrBuckets.clear(); // a spoofed flood: forget, never grow without end
      b = { open: new Bucket(this.L.openRatePerAddr, now), err: new Bucket(this.L.errRatePerAddr, now), at: now };
      this.addrBuckets.set(addr, b);
    }
    b.at = now;
    return b;
  }

  // A short refusal (3 or 7 bytes; every request it answers is at least that long), rate-limited.
  refuse(out, addr, port, code, now, peer) {
    this.c.refused[code] = (this.c.refused[code] ?? 0) + 1;
    if (!this.addrBucket(addr, now).err.take(1, now) || !this.errGlobal.take(1, now)) {
      this.c.errSuppressed++;
      return;
    }
    this.c.errSent++;
    const b = peer === undefined ? Uint8Array.from([MAGIC, 0x78, code]) : new Uint8Array(7);
    if (peer !== undefined) {
      b.set([MAGIC, 0x78, code]);
      new DataView(b.buffer).setUint32(3, peer);
    }
    this.send(out, b, addr, port);
  }

  async open(buf, addr, port, src, now, out) {
    const ip = ipBytes(addr);
    if ((buf.length !== 2 + TOKEN_LEN && buf.length !== 2 + TOKEN_LEN + COOKIE_LEN) || !ip) {
      this.c.junk++;
      return;
    }
    // The address check first: no token work, no session and no rate budget for a source that may be forged.
    if (buf.length === 2 + TOKEN_LEN || !this.cookieOk(buf.subarray(2 + TOKEN_LEN), ip, port, now)) {
      this.c.cookies++;
      if (!this.addrBucket(addr, now).err.take(1, now)) {
        this.c.errSuppressed++;
        return;
      }
      const b = new Uint8Array(2 + COOKIE_LEN);
      b[0] = MAGIC;
      b[1] = 0x63; // c
      b.set(this.cookie(ip, port, Math.floor(now / COOKIE_EPOCH_MS)), 2);
      this.send(out, b, addr, port);
      return;
    }
    if (!this.addrBucket(addr, now).open.take(1, now) || !this.openGlobal.take(1, now)) {
      this.refuse(out, addr, port, ERR.rate, now);
      return;
    }
    const t = await this.verify(buf.subarray(2, 2 + TOKEN_LEN), now);
    if (t.error) {
      this.refuse(out, addr, port, ERR[t.error], now);
      return;
    }
    const party = hex(t.party);
    let s = this.bySrc.get(src);
    if (s && (s.party !== party || s.role !== t.role)) {
      this.drop(s);
      s = null;
    }
    if (s) {
      s.last = now;
      this.c.refreshed++;
    } else {
      let p = this.parties.get(party);
      const guests = p ? p.guests.size : 0;
      let fromHere = 0;
      if (p && t.role === ROLE_GUEST) for (const g of p.guests.values()) if (g.addr === addr) fromHere++;
      if (
        this.bySrc.size >= this.L.maxSessions ||
        (this.perAddr.get(addr) ?? 0) >= this.L.maxPerAddr ||
        (t.role === ROLE_GUEST && (guests >= this.L.maxGuests || fromHere >= this.L.maxGuestsPerAddr))
      ) {
        this.refuse(out, addr, port, ERR.full, now);
        return;
      }
      if (!p) {
        p = { host: null, guests: new Map() };
        this.parties.set(party, p);
      }
      s = {
        addr, port, src, party, role: t.role, peer: 0, last: now,
        frames: new Bucket(this.L.frameRate, now), bytes: new Bucket(this.L.byteRate, now),
        ip, up: 0, down: 0,
      };
      if (t.role === ROLE_HOST) {
        // Only the party's mailbox owner gets a host token (the Worker checks it): a new host session is the host
        // itself on a new address (a restart, a NAT rebinding), so it replaces the old one.
        if (p.host) {
          this.drop(p.host);
          this.c.replacedHost++;
          p = this.parties.get(party) ?? { host: null, guests: new Map() };
          this.parties.set(party, p);
        }
        p.host = s;
      } else {
        do s.peer = this.randomU32() >>> 0;
        while (s.peer === 0 || p.guests.has(s.peer));
        p.guests.set(s.peer, s);
      }
      this.bySrc.set(src, s);
      this.perAddr.set(addr, (this.perAddr.get(addr) ?? 0) + 1);
      this.c.opened++;
    }
    const b = new Uint8Array(7);
    b[0] = MAGIC;
    b[1] = 0x6f; // o
    new DataView(b.buffer).setUint32(2, s.peer);
    b[6] = this.flags(s);
    this.send(out, b, addr, port);
  }

  data(buf, addr, port, src, now, out) {
    if (buf.length < 7 || buf.length > 6 + this.L.maxPayload) {
      this.c.junk++;
      return;
    }
    const s = this.bySrc.get(src);
    if (!s) {
      this.c.noSession++;
      this.refuse(out, addr, port, ERR.no_session, now);
      return;
    }
    // The peer field first, before the session's rate budget: a guest's own id (only it and its host know it), the
    // host's a guest of its party. A datagram with a forged source address cannot use up a session's budget.
    const peer = new DataView(buf.buffer, buf.byteOffset, buf.length).getUint32(2);
    const p = this.parties.get(s.party);
    const g = s.role === ROLE_HOST ? p && p.guests.get(peer) : null;
    if (s.role === ROLE_GUEST && peer !== s.peer) {
      this.c.junk++;
      return;
    }
    s.last = now;
    if (s.role === ROLE_HOST && !g) {
      this.c.unknownPeer++;
      this.refuse(out, addr, port, ERR.unknown_peer, now, peer);
      return;
    }
    if (!s.frames.take(1, now) || !s.bytes.take(buf.length, now)) {
      this.c.rateDropped++;
      return;
    }
    const payload = buf.subarray(6);
    if (s.role === ROLE_GUEST) {
      const h = p && p.host;
      if (!h) {
        this.c.noHost++;
        this.refuse(out, addr, port, ERR.no_host, now);
        return;
      }
      const f = new Uint8Array(12 + payload.length);
      f[0] = MAGIC;
      f[1] = 0x64; // d
      const v = new DataView(f.buffer);
      v.setUint32(2, s.peer);
      f.set(s.ip, 6);
      v.setUint16(10, s.port);
      f.set(payload, 12);
      s.up++;
      this.send(out, f, h.addr, h.port);
      return;
    }
    const f = new Uint8Array(6 + payload.length);
    f[0] = MAGIC;
    f[1] = 0x64;
    f.set(payload, 6);
    s.down++;
    this.send(out, f, g.addr, g.port);
  }

  drop(s) {
    if (this.bySrc.get(s.src) === s) this.bySrc.delete(s.src);
    const n = (this.perAddr.get(s.addr) ?? 1) - 1;
    if (n > 0) this.perAddr.set(s.addr, n);
    else this.perAddr.delete(s.addr);
    const p = this.parties.get(s.party);
    if (!p) return;
    if (p.host === s) p.host = null;
    if (s.role === ROLE_GUEST && p.guests.get(s.peer) === s) p.guests.delete(s.peer);
    if (!p.host && p.guests.size === 0) this.parties.delete(s.party);
  }

  // Idle sessions and old per-address buckets go (server.js calls this every few seconds).
  sweep() {
    const now = this.now();
    for (const s of [...this.bySrc.values()]) {
      if (now - s.last > this.L.idleMs) {
        this.drop(s);
        this.c.expired++;
      }
    }
    for (const [a, b] of this.addrBuckets) if (now - b.at > 10_000) this.addrBuckets.delete(a);
  }

  stats() {
    let hosts = 0;
    let guests = 0;
    for (const p of this.parties.values()) {
      if (p.host) hosts++;
      guests += p.guests.size;
    }
    return { sessions: this.bySrc.size, parties: this.parties.size, hosts, guests, ...this.c, refused: { ...this.c.refused } };
  }
}

export { ROLE_HOST, ROLE_GUEST };
