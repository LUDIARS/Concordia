import { mkdir, mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { resolveTeamSpawnCwd } from "./team-spawn-cwd.js";

// vitest runs with isolate: false, so a vi.mock of node:fs/promises is not reliable here:
// another test in the same run may load team-spawn-cwd.ts first. Use a real directory instead.
let workspaceRoot = "";

beforeAll(async () => {
  workspaceRoot = await mkdtemp(join(tmpdir(), "team-spawn-cwd-"));
  await mkdir(join(workspaceRoot, "Concordia"));
});

afterAll(async () => {
  if (workspaceRoot) await rm(workspaceRoot, { recursive: true, force: true });
});

describe("resolveTeamSpawnCwd", () => {
  it("resolves the sole team repository under the configured workspace roots", async () => {
    await expect(resolveTeamSpawnCwd({
      teamName: "Cc team",
      repoOrigins: ["https://github.com/LUDIARS/Concordia.git"],
      workspaceRoots: [join(workspaceRoot, "missing-root"), workspaceRoot],
    })).resolves.toEqual({ ok: true, cwd: join(workspaceRoot, "Concordia") });
  });

  it("reports a repository that is not under any workspace root", async () => {
    await expect(resolveTeamSpawnCwd({
      teamName: "Lictor team",
      repoOrigins: ["LUDIARS/Lictor"],
      workspaceRoots: [workspaceRoot],
    })).resolves.toEqual({
      ok: false,
      error: "team Lictor team repository is not available under workspace roots: Lictor",
    });
  });

  it("requires an explicit target when a team owns multiple repositories", async () => {
    await expect(resolveTeamSpawnCwd({
      teamName: "multi",
      repoOrigins: ["LUDIARS/Concordia", "LUDIARS/Lictor"],
      workspaceRoots: [workspaceRoot],
    })).resolves.toEqual({
      ok: false,
      error: "team multi has multiple repositories; specify project or cwd",
    });
  });
});
