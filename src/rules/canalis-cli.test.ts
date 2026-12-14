import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, describe, expect, it } from "vitest";
import { CanalisNotInstalled, canalisExecutable, installedCanalisPath, parseJsonLines, runCanalis, withConfigFile } from "./canalis-cli.js";

const roots: string[] = [];
afterEach(() => { for (const root of roots.splice(0)) rmSync(root, { recursive: true, force: true }); });
function repo(tag: string | null) {
  const root = mkdtempSync(join(tmpdir(), "cc-canalis-cli-"));
  roots.push(root);
  writeFileSync(join(root, "canalis.release.json"), JSON.stringify({ tag }));
  return root;
}
const exe = process.platform === "win32" ? "canalis.exe" : "canalis";

describe("Canalis executable lookup and process boundary", () => {
  it("prefers CANALIS_BIN, then the bootstrap install for the pinned tag", async () => {
    const root = repo("v1.2.3");
    expect(await canalisExecutable({ CANALIS_BIN: " /opt/canalis " }, root)).toBe("/opt/canalis");
    await expect(canalisExecutable({}, root)).rejects.toThrow(CanalisNotInstalled);
    mkdirSync(join(root, ".cache", "canalis", "v1.2.3"), { recursive: true });
    writeFileSync(join(root, ".cache", "canalis", "v1.2.3", exe), "");
    expect(await canalisExecutable({}, root)).toBe(join(root, ".cache", "canalis", "v1.2.3", exe));
    expect(await installedCanalisPath(repo("../evil"))).toBeNull();
  });

  it("returns stdout on success and the stderr message on failure, without a shell", async () => {
    expect(await runCanalis(process.execPath, ["-e", "process.stdout.write('a&b')"], { timeoutMs: 20_000 })).toBe("a&b");
    await expect(runCanalis(process.execPath, ["-e", "console.error('canalis: boom'); process.exit(1)"], { timeoutMs: 20_000 }))
      .rejects.toThrow("canalis: boom");
    await expect(runCanalis(join(tmpdir(), "no-such-canalis-binary"), [], { timeoutMs: 20_000 })).rejects.toThrow(CanalisNotInstalled);
    await expect(runCanalis(process.execPath, ["-e", "setTimeout(() => {}, 10000)"], { timeoutMs: 200 })).rejects.toThrow(/timed out/);
  });

  it("passes the config through a temporary file that is removed afterwards", async () => {
    let path = "";
    const read = await withConfigFile({ token: "secret" }, async (arg) => {
      path = arg.slice(1);
      return (await import("node:fs")).readFileSync(path, "utf8");
    });
    expect(JSON.parse(read)).toEqual({ token: "secret" });
    expect((await import("node:fs")).existsSync(path)).toBe(false);
    expect(parseJsonLines('{"a":1}\r\n\r\n{"b":2}\n')).toEqual([{ a: 1 }, { b: 2 }]);
  });
});
