import { describe, expect, it } from "vitest";
import { tsWorkerBootstrap } from "./module-worker.js";

describe("tsWorkerBootstrap", () => {
  it("loads the TypeScript entry through tsx's tsImport so the entry's .js imports resolve to .ts", () => {
    const code = tsWorkerBootstrap("file:///repo/node_modules/tsx/dist/esm/api/index.mjs", "file:///repo/src/metrics/w.ts");
    expect(code).toContain('import("file:///repo/node_modules/tsx/dist/esm/api/index.mjs")');
    expect(code).toContain('tsImport("file:///repo/src/metrics/w.ts", "file:///repo/src/metrics/w.ts")');
  });

  it("quotes paths so a quote in the path cannot break out of the string", () => {
    const code = tsWorkerBootstrap("file:///a/api.mjs", 'file:///a/"x".ts');
    expect(code).toContain('"file:///a/\\"x\\".ts"');
    expect(code).not.toContain('file:///a/"x".ts');
  });
});
