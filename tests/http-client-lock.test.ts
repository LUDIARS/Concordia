import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { verifyHttpClientLockUpdate } from "../tools/http-client-lock.mjs";

const before = JSON.parse(execFileSync("git", [
  "show", "51a59e57e3184623239af0c66529be743433642a:package-lock.json",
], { encoding: "utf8" }));
const current = JSON.parse(readFileSync(new URL("../package-lock.json", import.meta.url), "utf8"));
/**
 * 後から足した依存 (この更新とは別の変更) を外して比べる。 postgres と @ludiars/test-db は DB 移行の C-7 で足した
 * (spec/design/db-port.md §15.2・§15.8)。
 */
const LATER_DEPENDENCIES = [
  { name: "postgres", group: "dependencies" },
  { name: "@ludiars/test-db", group: "devDependencies" },
  // KVS の driver (移行の C-9。 spec/feature/kvs-signals.md)。
  { name: "ioredis", group: "dependencies" },
] as const;
/** 後から足した依存が連れてきた依存 (ioredis のもの)。 */
const LATER_TRANSITIVE = ["@ioredis/commands", "cluster-key-slot", "denque", "redis-errors", "redis-parser", "standard-as-callback"] as const;
const after = structuredClone(current);
for (const { name, group } of LATER_DEPENDENCIES) {
  delete after.packages[`node_modules/${name}`];
  delete after.packages[""][group][name];
}
for (const name of LATER_TRANSITIVE) delete after.packages[`node_modules/${name}`];
const releases = Object.fromEntries(["axios", "follow-redirects"].map((name) => {
  const { version, resolved, integrity } = after.packages[`node_modules/${name}`];
  return [name, { version, dist: { tarball: resolved, integrity } }];
}));

describe("axios and follow-redirects lockfile update", () => {
  it("preserves the dependency graph while updating both patched versions", () => {
    expect(verifyHttpClientLockUpdate(before, after, releases)).toBe(true);
  });

  it("rejects a partial update", () => {
    const changed = structuredClone(after);
    changed.packages["node_modules/follow-redirects"] = before.packages["node_modules/follow-redirects"];
    expect(verifyHttpClientLockUpdate(before, changed, releases)).toBe(false);
  });

  it("rejects a changed parent range", () => {
    const changed = structuredClone(after);
    changed.packages["node_modules/@slack/web-api"].dependencies.axios = "^1.21.0";
    expect(verifyHttpClientLockUpdate(before, changed, releases)).toBe(false);
  });

  it("rejects changes to an unrelated package", () => {
    const changed = structuredClone(after);
    changed.packages["node_modules/atomic-sleep"].version = "1.0.1";
    expect(verifyHttpClientLockUpdate(before, changed, releases)).toBe(false);
  });

  it("rejects integrity that differs from release metadata", () => {
    const changed = structuredClone(after);
    changed.packages["node_modules/axios"].integrity = "sha512-invalid";
    expect(verifyHttpClientLockUpdate(before, changed, releases)).toBe(false);
  });
});
