import { describe, expect, it, vi } from "vitest";
import { dispatchPlatformBuild } from "./dispatch-platform-build.js";

describe("dispatchPlatformBuild", () => {
  const saved = {
    requestId: "build-1",
    pullRequest: { repository: "LUDIARS/Concordia" },
    environment: { os: "macos" },
  } as const;

  it("skips out-of-scope repository and OS requests", async () => {
    const dispatch = vi.fn();
    expect(await dispatchPlatformBuild("LUDIARS/Concordia", [], saved, dispatch)).toEqual({ status: "skipped" });
    expect(await dispatchPlatformBuild("LUDIARS/Concordia", ["linux"], saved, dispatch)).toEqual({ status: "skipped" });
    expect(await dispatchPlatformBuild("LUDIARS/Revisor", ["macos"], saved, dispatch)).toEqual({ status: "skipped" });
    const other = { ...saved, pullRequest: { repository: "LUDIARS/Other" } };
    expect(await dispatchPlatformBuild("LUDIARS/Other", ["macos"], other, dispatch)).toEqual({ status: "skipped" });
    const windows = { ...saved, environment: { os: "windows" } } as const;
    expect(await dispatchPlatformBuild("LUDIARS/Concordia", ["windows"], windows, dispatch)).toEqual({ status: "skipped" });
    expect(dispatch).not.toHaveBeenCalled();
  });

  it("passes the saved request ID for a matching target", async () => {
    const reply = { status: "accepted", operationId: "operation-1" };
    const dispatch = vi.fn(async () => reply);
    expect(await dispatchPlatformBuild("ludiars/concordia", ["macos"], saved, dispatch)).toBe(reply);
    expect(dispatch).toHaveBeenCalledExactlyOnceWith("build-1");
  });
});
