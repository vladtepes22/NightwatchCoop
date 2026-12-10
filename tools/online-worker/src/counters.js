// Per-isolate request counters, read only through GET /v1/dev/counters when NW_DEV=1 (wrangler dev, load tests).
// Plain numbers per route or outcome; nothing about who sent what.

export const counters = { worker: {}, outcome: {}, do: {} };

export function count(group, key) {
  const g = counters[group];
  g[key] = (g[key] || 0) + 1;
}
