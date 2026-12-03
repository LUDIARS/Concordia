import { describe, expect, it } from "vitest";
import { applyViteLockPatch } from "../tools/vite-lock.mjs";

const lock = {
  lockfileVersion: 3,
  packages: {
    "": { devDependencies: { vite: "^6.0.0" } },
    "node_modules/vite": {
      version: "6.4.3",
      resolved: "old-tarball",
      integrity: "old-integrity",
      dependencies: { rollup: "^4.34.9" },
    },
    "node_modules/vitest": { dependencies: { vite: "^6.0.0 || ^7.0.0 || ^8.0.0" } },
    "node_modules/rollup": { version: "4.63.1" },
  },
};
const release = {
  name: "vite",
  version: "6.4.6",
  dist: { tarball: "new-tarball", integrity: "new-integrity" },
};

describe("Vite lockfile patch", () => {
  it("applies only the three release fields and preserves the input lock", () => {
    const before = structuredClone(lock);
    expect(applyViteLockPatch(lock, release)).toEqual({
      ...before,
      packages: {
        ...before.packages,
        "node_modules/vite": {
          ...before.packages["node_modules/vite"],
          version: "6.4.6",
          resolved: "new-tarball",
          integrity: "new-integrity",
        },
      },
    });
    expect(lock).toEqual(before);
  });

  it("rejects a baseline outside the requested update", () => {
    const changed = structuredClone(lock);
    changed.packages["node_modules/vite"].version = "5.4.0";
    expect(applyViteLockPatch(changed, release)).toBeNull();
  });

  it("rejects another major or missing distribution metadata", () => {
    expect(applyViteLockPatch(lock, { ...release, version: "7.3.8" })).toBeNull();
    expect(applyViteLockPatch(lock, { ...release, dist: { ...release.dist, integrity: "" } })).toBeNull();
  });
});
