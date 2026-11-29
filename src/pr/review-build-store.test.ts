import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { expect, it } from "vitest";
import { reviewBuildStore } from "./review-build-store.js";

it("stores one claim per identity and keeps it across recovery and completion", async () => {
  const root = await mkdtemp(join(tmpdir(), "cc-build-store-test-"));
  try {
    const id = "cc-" + "a".repeat(40);
    const store = reviewBuildStore(root);
    const competing = reviewBuildStore(root);
    const claims = await Promise.all([store.claim(id), competing.claim(id)]);
    expect(claims.filter(Boolean)).toEqual([true]);
    expect(await competing.list()).toEqual([]);
    const receipt = {
      requestId: "r-1", expiresAt: "2099-01-01T00:00:00.000Z", sessionId: "s-1",
      number: 7, headSha: "b".repeat(40), os: "macos" as const,
    };
    await store.record(id, receipt);
    expect(await competing.list()).toEqual([id]);
    expect(await competing.read(id)).toEqual(receipt);
    await competing.finish(id);
    expect(await store.list()).toEqual([]);
    expect(await store.claim(id)).toBe(false);
  } finally {
    await rm(root, { recursive: true, force: true });
  }
});
