import { execFileSync } from "node:child_process";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { expect, it } from "vitest";
import { parseReviewBuildProfiles, readReviewBuildChanges } from "./review-build-exchange.js";

const profile = {
  repository: "LUDIARS/Excubitor", os: "macos", arch: "arm64", toolchain: "clang@17",
  tests: ["native-build"], changePrefixes: ["src/native"], inputs: ["src/native/main.c"],
};

it("requires an explicit plan and validates scope, paths and OS uniqueness", () => {
  expect(parseReviewBuildProfiles(undefined)).toEqual([]);
  expect(parseReviewBuildProfiles(JSON.stringify([profile]))).toEqual([profile]);
  for (const profiles of [
    [{ ...profile, repository: "LUDIARS/Other" }],
    [{ ...profile, inputs: ["../outside"] }],
    [{ ...profile, tests: ["--os"] }],
    [profile, { ...profile, repository: "ludiars/excubitor" }],
  ]) {
    expect(() => parseReviewBuildProfiles(JSON.stringify(profiles))).toThrow();
  }
});

it("takes paths from the head side of the merge base, excluding changes on the base branch", async () => {
  const cwd = await mkdtemp(join(tmpdir(), "cc-build-diff-test-"));
  const git = (...args: string[]) => execFileSync("git", args, { cwd, encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] }).trim();
  try {
    git("init", "--initial-branch=main");
    git("config", "user.name", "review build fixture");
    git("config", "user.email", "review-build@example.invalid");
    git("commit", "--allow-empty", "-m", "root");
    git("branch", "feature");
    await writeFile(join(cwd, "base-only.txt"), "base");
    git("add", "base-only.txt");
    git("commit", "-m", "base");
    const baseSha = git("rev-parse", "HEAD");
    git("checkout", "feature");
    await writeFile(join(cwd, "head file.txt"), "head");
    git("add", "head file.txt");
    git("commit", "-m", "head");
    const headSha = git("rev-parse", "HEAD");
    await expect(readReviewBuildChanges({
      id: "pr-1", number: 1, status: "open", checkStatus: "queued", headRef: "feature",
      repository: profile.repository, baseSha, headSha,
    }, cwd)).resolves.toEqual(["head file.txt"]);
  } finally {
    await rm(cwd, { recursive: true, force: true });
  }
});
