import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [
    cloudflareTest({
      wrangler: { configPath: "./wrangler.jsonc" },
      // NW_TEST enables the clock / sweep hooks; NW_DEV lets tests pick a client IP (NW-Dev-IP). STATS_TOKEN and
      // STATS_SALT_KEY: test-only values (the real ones are Worker secrets, never in the repo).
      miniflare: { bindings: { NW_TEST: "1", NW_DEV: "1", STATS_TOKEN: "test-only-stats-token-0123456789abcdef",
        STATS_SALT_KEY: "test-only-stats-salt-key-0123456789abcdef" } },
    }),
  ],
  test: { include: ["test/**/*.test.js"], testTimeout: 30_000 },
});
