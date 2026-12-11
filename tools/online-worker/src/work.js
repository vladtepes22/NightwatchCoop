// Registration work (PROTOCOL.md 1.13, 2.3 register): how much a new identity must bring, and for which day.

import * as L from "./limits.js";

const DAY = 86_400_000;

export const workDay = (ms) => Math.floor(ms / DAY);

// The floor. `NW_POW_BITS` (0-32) replaces it under NW_DEV=1 only: tests and load runs, never production.
export function workBase(env) {
  const dev = env?.NW_DEV === "1" && typeof env.NW_POW_BITS === "string" && /^\d{1,2}$/.test(env.NW_POW_BITS);
  return dev ? Math.min(Number(env.NW_POW_BITS), L.POW_BITS_MAX) : L.POW_BITS;
}

// Bits asked of the next new identity when `count` were made today.
export function workNeed(base, count) {
  let more = 0;
  for (const [from, bits] of L.POW_STEPS) if (count >= from) more = bits;
  return Math.min(base + more, L.POW_BITS_MAX);
}

// Work is for one UTC day; yesterday's still counts for the first minutes of today (a launcher that started at 23:59).
export function workDayOk(day, now) {
  const d = workDay(now);
  return day === d || (day === d - 1 && now - d * DAY < L.POW_DAY_GRACE_MS);
}
