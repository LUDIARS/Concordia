import { afterEach, describe, expect, it, vi } from "vitest";

afterEach(() => {
  vi.doUnmock("node:child_process");
  vi.doUnmock("node:fs");
  vi.doUnmock("./install-canalis.mjs");
  vi.restoreAllMocks();
  vi.resetModules();
});

describe("Canalis dependency provisioning", () => {
  it("installs the pinned Canalis executable instead of building the TypeScript library", async () => {
    vi.resetModules();
    const exec = vi.fn();
    const installCanalis = vi.fn(async () => null);
    vi.doMock("node:child_process", () => ({ execFileSync: exec }));
    vi.doMock("node:fs", () => ({ existsSync: () => true }));
    vi.doMock("./install-canalis.mjs", () => ({ installCanalis }));
    vi.spyOn(process.stdout, "write").mockImplementation(() => true);
    await import("./bootstrap.mjs");
    expect(installCanalis).toHaveBeenCalledOnce();
    const calls = exec.mock.calls;
    expect(calls.some(([, , opts]) => /[\\/]lib[\\/]canalis$/.test(opts?.cwd ?? ""))).toBe(false);
    expect(calls.some(([, args]) => args.some((arg) => /tsconfig\.canalis|patch-canalis-notion|playwright/.test(arg)))).toBe(false);
  });
});
