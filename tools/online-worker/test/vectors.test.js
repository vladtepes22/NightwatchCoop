// The shared vectors checked inside the Workers runtime (the Node side runs in `npm test` too).
import { describe, it, expect } from "vitest";
import js from "./vectors/js.json";
import { checkVectors, REQUIRED_OPS } from "./vectors/check.js";

// cs.json is written by the launcher's tests; absent until then.
const optional = import.meta.glob("./vectors/cs.json", { eager: true, import: "default" });
const cs = optional["./vectors/cs.json"];

describe("shared crypto vectors", () => {
  it("js.json passes in the Workers runtime", async () => {
    expect(js.producer).toBe("js");
    expect(await checkVectors(js)).toEqual([]);
  });

  it("js.json covers every op", () => {
    const ops = new Set(js.vectors.map((v) => v.op));
    for (const op of REQUIRED_OPS) expect(ops.has(op)).toBe(true);
  });

  it.skipIf(!cs)("cs.json (written by the launcher) passes", async () => {
    expect(cs.schema).toBe(1);
    expect(await checkVectors(cs)).toEqual([]);
  });
});
