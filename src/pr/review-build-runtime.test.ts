import { afterEach, describe, expect, it, vi } from "vitest";
import type { BuildDispatchResult } from "./excubitor-build-dispatch.js";
import type { ReviewBuildProfile } from "./review-build-policy.js";
import { createReviewBuildRuntime } from "./review-build-runtime.js";
import type { PendingReviewBuild } from "./review-build-store.js";
import type { RevisorLocalPrSummary } from "./revisor-local-pr-types.js";

const macos: ReviewBuildProfile = {
  repository: "LUDIARS/Concordia", os: "macos", changePrefixes: ["src/native"],
  tests: ["native"], inputs: ["src/native/main.c"], arch: "arm64", toolchain: "clang@17",
};
const linux: ReviewBuildProfile = { ...macos, os: "linux", arch: "x64" };
const pr = {
  id: "pr-42", number: 42, repository: macos.repository, headRef: "feat/native",
  headSha: "a".repeat(40), baseSha: "b".repeat(40), status: "open", checkStatus: "queued", sessionId: "s-1",
};

function setup(paths: string[], receipt: BuildDispatchResult = { status: "accepted", operationId: "op" }) {
  vi.useFakeTimers();
  const claimed = new Set<string>();
  const pending = new Map<string, PendingReviewBuild>();
  const store = {
    claim: async (id: string) => {
      if (claimed.has(id)) return false;
      claimed.add(id);
      return true;
    },
    record: async (id: string, build: PendingReviewBuild) => { pending.set(id, build); },
    list: async () => [...pending.keys()],
    read: async (id: string) => pending.get(id) ?? null,
    finish: async (id: string) => { pending.delete(id); },
  };
  const deps = {
    profiles: [macos, linux], store,
    changedPaths: vi.fn(async () => paths),
    exportRequest: vi.fn(async (_pr: RevisorLocalPrSummary, _cwd: string, profile: ReviewBuildProfile) => ({
      requestId: `build-${profile.os}`, expiresAt: "2099-01-01T00:00:00.000Z",
      pullRequest: { repository: profile.repository }, environment: { os: profile.os },
    })),
    dispatch: vi.fn(async () => receipt),
    reconcile: vi.fn(async (): Promise<BuildDispatchResult> => ({
      status: "ingested", operationId: "op", verdict: { classification: "failed" },
    })),
    notify: vi.fn(), warn: vi.fn(),
  };
  const runtime = createReviewBuildRuntime(deps);
  const owner = runtime.start();
  return { ...deps, runtime, stop: owner.stop };
}

afterEach(() => vi.useRealTimers());

describe("OS builds after local PR submission", () => {
  it("writes and delivers nothing for non-core repositories or unmatched paths", async () => {
    const h = setup(["docs/readme.md", "src/native-tools/main.c"]);
    await h.runtime.submitted({ ...pr, repository: "LUDIARS/Other" }, ".");
    expect(h.changedPaths).not.toHaveBeenCalled();
    await h.runtime.submitted(pr, ".");
    await vi.advanceTimersByTimeAsync(0);
    expect(h.exportRequest).not.toHaveBeenCalled();
    expect(h.dispatch).not.toHaveBeenCalled();
    expect(h.reconcile).not.toHaveBeenCalled();
    h.stop();
  });

  it("writes and dispatches exactly one request per matching OS across repeated submissions", async () => {
    const h = setup(["src/native/main.c", "src/native/second.c"]);
    await Promise.all([h.runtime.submitted(pr, "."), h.runtime.submitted(pr, ".")]);
    await h.runtime.submitted(pr, ".");
    expect(h.exportRequest.mock.calls.map(([, , profile]) => profile.os)).toEqual(["macos", "linux"]);
    expect(h.dispatch.mock.calls).toEqual([["build-macos"], ["build-linux"]]);
    h.stop();
  });

  it("reconciles only the saved IDs after response loss and reports results independently of review", async () => {
    const h = setup(["src/native/main.c"], { status: "unknown", reason: "excubitor_dispatch_unconfirmed" });
    const reviewed = Object.freeze({ ...pr, checkStatus: "test_ok" });
    await h.runtime.submitted(reviewed, ".");
    expect(h.notify).not.toHaveBeenCalled();
    h.stop();
    const restarted = h.runtime.start();
    await vi.advanceTimersByTimeAsync(0);
    expect(h.dispatch).toHaveBeenCalledTimes(2);
    expect(h.reconcile.mock.calls).toEqual([["build-macos"], ["build-linux"]]);
    expect(h.notify).toHaveBeenCalledWith("s-1", expect.stringMatching(/macos.*failed.*executor-reported/));
    expect(reviewed.checkStatus).toBe("test_ok");
    restarted.stop();
  });
});
