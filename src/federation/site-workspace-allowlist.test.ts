/** SPEC-FED-SITE-WORKSPACES: 本社は作業ディレクトリを指定できず、 拠点が自分の許可リストから選ぶ。 */
import { mkdir, mkdtemp, realpath, rm, symlink } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { isUnsafeSiteWorkspacePath, parseSiteWorkspaceAllowlist, selectSiteWorkspace } from "./site-workspace-allowlist.js";
import { createSiteWorkspaceResolver, pinSiteWorkspaces, readSiteWorkspaceAllowlist, SITE_WORKSPACES_ENV, type PinnedSiteWorkspaces } from "./site-workspace-env.js";

describe("parseSiteWorkspaceAllowlist", () => {
  it("parses bare keys and key=absolute-path entries, rejecting bad or duplicate ones", () => {
    const allowlist = parseSiteWorkspaceAllowlist("Concordia; Other=D:/work/other\n../up, rel=relative/path, concordia, bad key=C:/x");
    expect(allowlist.entries).toEqual([{ key: "Concordia", path: null }, { key: "Other", path: "D:/work/other" }]);
    expect(allowlist.rejected).toBe(4);
  });

  it("is empty when unset", () => {
    expect(parseSiteWorkspaceAllowlist(undefined)).toEqual({ entries: [], rejected: 0 });
    expect(readSiteWorkspaceAllowlist({})).toEqual({ entries: [], rejected: 0 });
  });
});

describe("selectSiteWorkspace", () => {
  const two = parseSiteWorkspaceAllowlist("Concordia;Pagus");
  const one = parseSiteWorkspaceAllowlist("Concordia");

  it("selects the named key (case-insensitive) and refuses keys outside the allowlist", () => {
    expect(selectSiteWorkspace(two, "pagus")).toEqual({ ok: true, entry: { key: "Pagus", path: null } });
    expect(selectSiteWorkspace(two, "Secret")).toEqual({ ok: false, reason: "not_allowed" });
    expect(selectSiteWorkspace(two, "../Concordia")).toEqual({ ok: false, reason: "invalid_key" });
  });

  it("picks the only entry when HQ names none, and refuses to guess among several", () => {
    expect(selectSiteWorkspace(one, undefined)).toEqual({ ok: true, entry: { key: "Concordia", path: null } });
    expect(selectSiteWorkspace(two, undefined)).toEqual({ ok: false, reason: "key_required" });
  });

  it("refuses everything when the site has no allowlist (fail-closed)", () => {
    expect(selectSiteWorkspace(parseSiteWorkspaceAllowlist(""), "Concordia")).toEqual({ ok: false, reason: "not_configured" });
  });
});

describe("createSiteWorkspaceResolver", () => {
  it("resolves bare keys under the workspace roots and refuses links escaping the root", async () => {
    const temp = await realpath(await mkdtemp(join(tmpdir(), "cc-site-ws-")));
    try {
      const root = join(temp, "root");
      const outside = join(temp, "outside");
      await mkdir(join(root, "Concordia"), { recursive: true });
      await mkdir(outside);
      await symlink(outside, join(root, "escape"), "junction");
      const warnings: string[] = [];
      const pinned = await pinSiteWorkspaces({
        allowlist: readSiteWorkspaceAllowlist({ [SITE_WORKSPACES_ENV]: `Concordia;escape;Missing;Explicit=${outside}` }),
        workspaceRoots: [root],
        homeDir: null,
        log: { warn: (message) => warnings.push(message) },
      });
      const resolve = createSiteWorkspaceResolver(() => pinned);
      expect(await resolve("Concordia")).toEqual({ ok: true, key: "Concordia", cwd: join(root, "Concordia") });
      expect(await resolve("Explicit")).toEqual({ ok: true, key: "Explicit", cwd: outside });
      expect((await resolve("escape")).ok).toBe(false);
      expect((await resolve("Missing")).ok).toBe(false);
      const refused = await resolve("NotListed");
      expect(refused.ok).toBe(false);
      // 拠点のパスは理由に書かない。
      expect(refused.ok ? "" : refused.error).not.toContain(temp);
    } finally {
      await rm(temp, { recursive: true, force: true });
    }
  });
});

describe("pinned site workspaces (中 10)", () => {
  it("fixes the resolved path at startup: later changes to the workspace roots do not move it", async () => {
    const temp = await realpath(await mkdtemp(join(tmpdir(), "cc-site-ws-pin-")));
    try {
      const rootA = join(temp, "a");
      const rootB = join(temp, "b");
      await mkdir(join(rootA, "repo"), { recursive: true });
      await mkdir(join(rootB, "repo"), { recursive: true });
      let roots = [rootA];
      const allowlist = readSiteWorkspaceAllowlist({ [SITE_WORKSPACES_ENV]: "repo" });
      const pinned: PinnedSiteWorkspaces = await pinSiteWorkspaces({ allowlist, workspaceRoots: roots, homeDir: null, log: { warn: () => {} } });
      const resolve = createSiteWorkspaceResolver(() => pinned);
      roots = [rootB];
      expect(roots).toEqual([rootB]);
      expect(await resolve("repo")).toEqual({ ok: true, key: "repo", cwd: join(rootA, "repo") });
    } finally {
      await rm(temp, { recursive: true, force: true });
    }
  });

  it("refuses drive roots, the home directory and UNC paths", async () => {
    expect(isUnsafeSiteWorkspacePath("C:\\", null)).toBe(true);
    expect(isUnsafeSiteWorkspacePath("D:", null)).toBe(true);
    expect(isUnsafeSiteWorkspacePath("/", null)).toBe(true);
    expect(isUnsafeSiteWorkspacePath("\\\\server\\share\\repo", null)).toBe(true);
    expect(isUnsafeSiteWorkspacePath("C:\\Users\\operator", "C:\\Users\\operator")).toBe(true);
    expect(isUnsafeSiteWorkspacePath("C:\\work\\repo", "C:\\Users\\operator")).toBe(false);
    const warnings: string[] = [];
    const pinned = await pinSiteWorkspaces({
      allowlist: readSiteWorkspaceAllowlist({ [SITE_WORKSPACES_ENV]: `home=${tmpdir()}` }),
      workspaceRoots: [], homeDir: await realpath(tmpdir()), log: { warn: (message) => warnings.push(message) },
    });
    expect(pinned.paths.size).toBe(0);
    expect(warnings.join("\n")).toContain("not used");
  });
});
