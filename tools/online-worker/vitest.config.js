import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vitest/config";

export default defineConfig({
  plugins: [
    cloudflareTest({
      wrangler: { configPath: "./wrangler.jsonc" },
      // NW_TEST enables the clock / sweep hooks; NW_DEV lets tests pick a client IP (NW-Dev-IP).
      miniflare: { bindings: { NW_TEST: "1", NW_DEV: "1" } },
    }),
  ],
  test: { include: ["test/**/*.test.js"], testTimeout: 30_000 },
});
