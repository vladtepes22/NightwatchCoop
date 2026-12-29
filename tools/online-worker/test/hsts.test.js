// Every answer of the Worker carries Strict-Transport-Security, this host only and not for the preload list.
import { describe, it, expect } from "vitest";
import { exports } from "cloudflare:workers";
import { BASE, raw, freshIp } from "./helpers.js";

const HSTS = "max-age=31536000";
const hsts = (res) => res.headers.get("strict-transport-security");

describe("HSTS", () => {
  it("is on answers, refusals and unknown paths", async () => {
    for (const [path, init, status] of [
      ["/v1/info", { headers: { "nw-dev-ip": freshIp() } }, 200],
      ["/nothing", {}, 404],
      ["/v1/ws/presence", { headers: { "nw-dev-ip": freshIp() } }, 426],
      ["/v1/stats/join", { method: "POST", headers: { "nw-dev-ip": freshIp(), "content-type": "text/plain" }, body: "x" }, 415],
    ]) {
      const res = await raw(path, init);
      expect([path, res.status, hsts(res)]).toEqual([path, status, HSTS]);
    }
  });

  it("is on the lobby list, fresh and from the cache", async () => {
    for (let i = 0; i < 2; i++) {
      const res = await raw("/v1/lobby", { headers: { "nw-dev-ip": freshIp() } });
      expect([res.status, hsts(res)]).toEqual([200, HSTS]);
    }
  });

  it("leaves a socket upgrade working", async () => {
    const res = await exports.default.fetch(BASE + "/v1/ws/presence", { headers: { upgrade: "websocket", "nw-dev-ip": freshIp() } });
    expect([res.status, hsts(res)]).toEqual([101, HSTS]);
    expect(res.webSocket).toBeTruthy();
    res.webSocket.accept();
    res.webSocket.close();
  });
});
