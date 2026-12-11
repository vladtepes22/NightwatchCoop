import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [
    cloudflareTest({
      wrangler: { configPath: "./wrangler.jsonc" },
      // NW_TEST enables the clock / sweep hooks; NW_DEV lets tests pick a client IP (NW-Dev-IP) and, with NW_POW_BITS,
      // a small registration work (the suite registers hundreds of identities). STATS_TOKEN and STATS_SALT_KEY:
      // test-only values (the real ones are Worker secrets, never in the repo).
      miniflare: { bindings: { NW_TEST: "1", NW_DEV: "1", NW_POW_BITS: "4", STATS_TOKEN: "test-only-stats-token-0123456789abcdef",
        STATS_SALT_KEY: "test-only-stats-salt-key-0123456789abcdef",
        // Relay tokens (PROTOCOL 11): the test-only seed of tools/relay-server/test/vectors.json; never a deployed key.
        RELAY_ADDRS: "relay.test.invalid:9410", RELAY_KEY: "AwoRGB8mLTQ7QklQV15lbHN6gYiPlp2kq7K5wMfO1dw",
        // Owner broadcasts (PROTOCOL 12): a test-only admin token, and the public key of the test-only seed
        // SHA-256("nw-vector-key/BC_sign") (test/broadcast.test.js), honoured only with NW_TEST=1; never deployed keys.
        BROADCAST_TOKEN: "test-only-broadcast-token-0123456789abcdef", NW_BROADCAST_TEST_PUB: "LKkOEmJ_QFYspFGS2KxeKRbt5ahTnLpGYHf7eARuMV4" } },
    }),
  ],
  test: { include: ["test/**/*.test.js"], testTimeout: 30_000 },
});
