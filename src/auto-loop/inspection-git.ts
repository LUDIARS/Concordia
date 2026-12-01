import { execFile } from "node:child_process";
import { promisify } from "node:util";
import type { InspectionSource } from "./inspection.js";

const git = promisify(execFile);

/** @implements CC-AL-INV-03 */
export const gitInspectionSource: InspectionSource = {
  async mainRevision(repoPath) {
    const { stdout } = await git("git", ["rev-parse", "--verify", "refs/heads/main"], {
      cwd: repoPath, timeout: 4000,
    });
    return stdout.trim();
  },
  async readTrackedFile(repoPath, revision, path) {
    const { stdout } = await git("git", ["show", `${revision}:${path}`], {
      cwd: repoPath, timeout: 4000, maxBuffer: 512_000,
    });
    return stdout;
  },
};
