// Reads the private player statistics (GET /v1/stats, PROTOCOL.md 2.3) and prints a compact table.
//   NW_STATS_TOKEN=<token> [NW_ONLINE_SERVER=https://api.nightwatchlauncher.com] node scripts/stats.mjs
// The token is the Worker secret STATS_TOKEN; it is read from the environment only, never from a file.

const server = (process.env.NW_ONLINE_SERVER || "https://api.nightwatchlauncher.com").replace(/\/+$/, "");
const token = process.env.NW_STATS_TOKEN || "";
if (!token) {
  console.error("Set NW_STATS_TOKEN to the Worker's STATS_TOKEN secret.");
  process.exit(2);
}

const res = await fetch(`${server}/v1/stats`, { headers: { authorization: `Bearer ${token}` } });
if (res.status === 404) {
  console.error("404: wrong token, no STATS_TOKEN set on the Worker (32 characters at least), or an old Worker.");
  process.exit(1);
}
if (!res.ok) {
  console.error(`HTTP ${res.status}`);
  process.exit(1);
}
const s = await res.json();

const pad = (v, n) => String(v).padStart(n);
const OUTCOMES = ["direct", "ipv6", "member_relay", "relay", "vpn", "failed", "refused"];
const SHORT = { direct: "direct", ipv6: "ipv6", member_relay: "member", relay: "relay", vpn: "vpn", failed: "failed", refused: "refused" };

console.log(`server ${server}  at ${new Date(s.server_ms).toISOString().slice(0, 16).replace("T", " ")} UTC`);
console.log(`online now ${s.online_now}`);
console.log(`max online ${s.max_online.online} (${s.max_online.day})`);
console.log(`max daily players ${s.max_daily_players.players} (${s.max_daily_players.day})`);
console.log(`max weekly players ${s.max_weekly_players.players} (${s.max_weekly_players.week})`);

console.log("\nday         players  peak  " + OUTCOMES.map((o) => pad(SHORT[o], 7)).join(" "));
for (const d of s.days.slice(-14)) {
  console.log(`${d.day}  ${pad(d.players, 7)}  ${pad(d.peak_online, 4)}  ` + OUTCOMES.map((o) => pad(d.joins[o], 7)).join(" "));
}

console.log("\nweek      players");
for (const w of s.weeks.slice(-8)) console.log(`${w.week}  ${pad(w.players, 7)}`);
console.log("\n(the current day and week are running values)");
