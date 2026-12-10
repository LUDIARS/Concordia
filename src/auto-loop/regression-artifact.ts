import { execFile } from "node:child_process";
import { promisify } from "node:util";
import { gitInspectionSource } from "./inspection-git.js";
import type { Regression, TestArtifact } from "./regression-repository.js";

const git = promisify(execFile);

export function regressionManifest(id: string): string {
  return `.concordia/auto-loop-regressions/${id}.json`;
}

export function parseRegressionArtifact(text: string): TestArtifact {
  const raw: unknown = JSON.parse(text);
  if (!raw || typeof raw !== "object" || !("paths" in raw) || !Array.isArray(raw.paths)
    || raw.paths.length < 1 || raw.paths.length > 10) throw new Error("Invalid regression artifact");
  const paths = raw.paths as unknown[];
  if (!paths.every((path): path is string => typeof path === "string" && path.length <= 240
    && path.split("/").every(segment => /^[a-z0-9_.-]+$/i.test(segment) && !segment.endsWith(".")
      && !/^(?:\.git$|(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$))/i.test(segment))
    && !/^\.concordia(?:\/|$)/i.test(path))
    || new Set(paths.map(path => path.toLowerCase())).size !== paths.length) throw new Error("Invalid regression artifact paths");
  return { paths };
}

export async function readMergedRegression(regression: Regression, revision: string): Promise<TestArtifact> {
  validateRevision(revision);
  const manifest = regressionManifest(regression.id);
  const artifact = parseRegressionArtifact(await gitInspectionSource.readTrackedFile(regression.repoPath, revision, manifest));
  const paths = [manifest, ...artifact.paths];
  const files = await gitOutput(regression.repoPath, revision, "ls-tree", "-z", "-r", revision, "--", ...paths);
  const added = await gitOutput(regression.repoPath, revision, "diff-tree", "--no-commit-id", "--name-only",
    "--diff-filter=A", "-z", "-r", `${revision}^1`, revision, "--", ...paths);
  if (files.split("\0").filter(Boolean).length !== paths.length
    || !files.split("\0").filter(Boolean).every(line => /^100(?:644|755) blob /.test(line))
    || paths.some(path => !added.split("\0").includes(path))) {
    throw new Error("Merged regression does not own all declared files");
  }
  return artifact;
}

export async function verifyMergedRegressionRemoval(regression: Regression, revision: string): Promise<void> {
  if (!regression.artifact) throw new Error("Regression artifact is missing");
  const paths = [regressionManifest(regression.id), ...regression.artifact.paths];
  const remaining = await gitOutput(regression.repoPath, revision, "ls-tree", "-z", "-r", revision, "--", ...paths);
  if (remaining) throw new Error("Merged removal still contains regression files");
}

async function gitOutput(cwd: string, revision: string, ...args: string[]): Promise<string> {
  validateRevision(revision);
  const { stdout } = await git("git", ["--literal-pathspecs", ...args], { cwd, timeout: 4000, maxBuffer: 512_000 });
  return stdout;
}

function validateRevision(revision: string): void {
  if (!/^(?:[a-f0-9]{40}|[a-f0-9]{64})$/.test(revision)) throw new Error("Invalid merge revision");
}
