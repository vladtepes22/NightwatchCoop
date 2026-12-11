// Shared socket helpers for the Hub and Mailbox objects: frame caps, token bucket, attachments.

import { FRAME_CAP, BUCKET_SIZE, BUCKET_REFILL_MS } from "./limits.js";
import { b64uEncode, randomBytes } from "./bytes.js";

export const CLOSE = {
  POLICY: 1008, // rate, size, ban
  UNSUPPORTED: 1003, // binary frame
  REPLACED: 4000, // a newer socket of the same identity took the place
  AUTH_FAILED: 4001,
  AUTH_TIMEOUT: 4002,
  NOT_REGISTERED: 4003,
  MBOX_SOCKETS: 4004, // the mailbox's 16 non-owner places are taken
};

export function newAttachment(now) {
  return { s: b64uEncode(randomBytes(9)), n: b64uEncode(randomBytes(32)), o: now, k: null, t: BUCKET_SIZE, r: now };
}

export function frameBytes(message) {
  if (typeof message !== "string") return -1;
  if (message.length * 3 <= FRAME_CAP) return message.length; // cannot be over the cap
  return new TextEncoder().encode(message).length;
}

// Token bucket on the attachment (10 frames, one back per second). Returns false when empty.
export function takeToken(a, now) {
  const refill = Math.floor((now - a.r) / BUCKET_REFILL_MS);
  if (refill > 0) {
    a.t = Math.min(BUCKET_SIZE, a.t + refill);
    a.r += refill * BUCKET_REFILL_MS;
  }
  if (a.r > now) a.r = now;
  if (a.t < 1) return false;
  a.t -= 1;
  return true;
}

export function send(ws, obj) {
  try {
    ws.send(JSON.stringify(obj));
    return true;
  } catch {
    return false;
  }
}

export function closeWs(ws, code, reason) {
  try {
    ws.close(code, reason);
  } catch {
    // already closed
  }
}

// Sliding-window counter over timestamps (in memory).
export class Window {
  constructor() {
    this.map = new Map();
  }
  count(key, now, spanMs) {
    const list = this.map.get(key);
    if (!list) return 0;
    while (list.length && list[0] <= now - spanMs) list.shift();
    if (!list.length) this.map.delete(key);
    return list.length;
  }
  add(key, now) {
    let list = this.map.get(key);
    if (!list) this.map.set(key, (list = []));
    list.push(now);
  }
  // true and counted when under the cap
  hit(key, now, spanMs, cap) {
    if (this.count(key, now, spanMs) >= cap) return false;
    this.add(key, now);
    return true;
  }
  purge(now, spanMs) {
    for (const [k, list] of this.map) {
      while (list.length && list[0] <= now - spanMs) list.shift();
      if (!list.length) this.map.delete(k);
    }
  }
}
