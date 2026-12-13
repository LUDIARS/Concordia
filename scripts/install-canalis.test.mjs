import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, describe, expect, it, vi } from "vitest";
import { installCanalis, resolveAsset, sha256Hex, tarCommand } from "./install-canalis.mjs";

const archiveBytes = Buffer.from("fake archive");
const pinned = sha256Hex(archiveBytes);
const manifest = (sha256 = pinned) => ({
  tag: "v9.9.9",
  assets: {
    "win32-x64": { name: "canalis-windows-x64.zip", sha256 },
    "linux-x64": { name: "canalis-linux-x64.tar.gz", sha256 },
  },
});
const binaryName = process.platform === "win32" ? "canalis.exe" : "canalis";
const roots = [];
function tempRoot() {
  const root = mkdtempSync(join(tmpdir(), "cc-canalis-"));
  roots.push(root);
  return root;
}
const okFetch = () => vi.fn(async () => ({ ok: true, status: 200, arrayBuffer: async () => archiveBytes }));
const fakeExtract = (archive, dir) => writeFileSync(join(dir, binaryName), "bin");
const quiet = () => undefined;

afterEach(() => {
  for (const root of roots.splice(0)) rmSync(root, { recursive: true, force: true });
});

describe("Canalis Release install (pinned sha256)", () => {
  it("builds the Release URL for the platform asset", () => {
    expect(resolveAsset(manifest(), "linux", "x64")).toEqual({
      tag: "v9.9.9", name: "canalis-linux-x64.tar.gz", sha256: pinned, binary: "canalis",
      url: "https://github.com/LUDIARS/Canalis/releases/download/v9.9.9/canalis-linux-x64.tar.gz",
    });
    expect(resolveAsset(manifest(), "win32", "x64").binary).toBe("canalis.exe");
  });

  it("skips (without downloading) when the sha256 is not pinned or the platform has no asset", () => {
    expect(resolveAsset(manifest(null), "win32", "x64").skip).toMatch(/not pinned/);
    expect(resolveAsset(manifest(), "darwin", "arm64").skip).toMatch(/darwin-arm64/);
    expect(resolveAsset({ ...manifest(), tag: "../x" }, "linux", "x64").skip).toMatch(/tag/);
  });

  it("verifies, unpacks and reuses an existing install", async () => {
    if (!resolveAsset(manifest(), process.platform, process.arch).url) return;
    const root = tempRoot();
    const fetch = okFetch();
    const binary = await installCanalis({ root, env: {}, manifest: manifest(), fetch, extract: fakeExtract, log: quiet });
    expect(binary).toBe(join(root, ".cache", "canalis", "v9.9.9", binaryName));
    expect(readFileSync(binary, "utf8")).toBe("bin");
    expect(existsSync(join(root, ".cache", "canalis", "v9.9.9.partial"))).toBe(false);
    await installCanalis({ root, env: {}, manifest: manifest(), fetch, extract: fakeExtract, log: quiet });
    expect(fetch).toHaveBeenCalledOnce();
  });

  it("rejects an asset whose sha256 differs from the pinned value and installs nothing", async () => {
    if (!resolveAsset(manifest(), process.platform, process.arch).url) return;
    const root = tempRoot();
    const pinnedOther = "0".repeat(64);
    await expect(installCanalis({ root, env: {}, manifest: manifest(pinnedOther), fetch: okFetch(), extract: fakeExtract, log: quiet }))
      .rejects.toThrow(/sha256 mismatch/);
    expect(existsSync(join(root, ".cache", "canalis", "v9.9.9"))).toBe(false);
  });

  it("unpacks the Windows zip with the System32 tar, not a GNU tar from PATH", () => {
    expect(tarCommand("win32", { SystemRoot: "C:/Windows" })).toBe(join("C:/Windows", "System32", "tar.exe"));
    expect(tarCommand("linux", {})).toBe("tar");
  });

  it("does not download when CANALIS_BIN is set", async () => {
    const fetch = okFetch();
    expect(await installCanalis({ root: tempRoot(), env: { CANALIS_BIN: "C:/x/canalis.exe" }, manifest: manifest(), fetch, log: quiet })).toBeNull();
    expect(fetch).not.toHaveBeenCalled();
  });
});
