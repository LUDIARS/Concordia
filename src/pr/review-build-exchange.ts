import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Writable } from "node:stream";
import { pathToFileURL } from "node:url";
import { promisify } from "node:util";
import { z } from "zod";
import type { SavedBuildRequest } from "./dispatch-platform-build.js";
import type { ReviewBuildProfile } from "./review-build-policy.js";
import type { RevisorLocalPrSummary } from "./revisor-local-pr-types.js";

const exec = promisify(execFile);
const SHA = /^[0-9a-f]{40}$/;
const MAX_BYTES = 64 * 1024 * 1024;
const gitOptions = (cwd: string) => ({
  cwd, windowsHide: true, timeout: 10_000, env: { ...process.env, GIT_NO_LAZY_FETCH: "1" },
});
const optionValue = z.string().trim().min(1).refine(value => !value.startsWith("--"));
const repoPath = optionValue.refine(value => /^[a-zA-Z0-9_. /-]+$/.test(value)
  && value.split("/").every(part => !!part && part !== "." && part !== ".." && part.toLowerCase() !== ".git"));
const profiles = z.array(z.object({
  repository: z.string().regex(/^ludiars\/(concordia|excubitor|revisor)$/i),
  os: z.enum(["macos", "linux"]),
  changePrefixes: z.array(repoPath).min(1),
  tests: z.array(optionValue).min(1),
  inputs: z.array(repoPath).min(1),
  arch: optionValue,
  toolchain: optionValue.refine(value => /^.+@[^@]+$/.test(value)),
}).strict()).refine(rows => new Set(rows.map(row => row.repository.toLowerCase() + "/" + row.os)).size === rows.length);

export function parseReviewBuildProfiles(value: string | undefined): readonly ReviewBuildProfile[] {
  return value === undefined ? [] : profiles.parse(JSON.parse(value));
}

export async function readReviewBuildChanges(pr: RevisorLocalPrSummary, cwd: string): Promise<string[]> {
  const { baseSha, headSha } = pr;
  if (!baseSha || !headSha || !SHA.test(baseSha) || !SHA.test(headSha)) throw new Error("review_build_refs_missing");
  const { stdout } = await exec("git", [
    "diff", "--merge-base", "--no-ext-diff", "--no-textconv", "--no-renames", "--name-only", "-z", baseSha, headSha, "--",
  ], { ...gitOptions(cwd), maxBuffer: 8 * 1024 * 1024 });
  return stdout.split("\0").filter(Boolean);
}

interface ManifestInput {
  path: string;
  size: number;
  sha256: string;
  gitBlob: string;
  absolute: string;
}

interface RevisorInputPolicy {
  normalizeInputPath(value: string): string;
  assertInputSize(path: string, size: number): void;
}

async function snapshotInputs(cwd: string, head: string, inputs: readonly string[], temp: string, policy: RevisorInputPolicy): Promise<ManifestInput[]> {
  const manifest: ManifestInput[] = [];
  let bytesLeft = MAX_BYTES;
  for (const input of inputs) {
    const path = policy.normalizeInputPath(input);
    const options = gitOptions(cwd);
    const { stdout: entry } = await exec("git", ["--literal-pathspecs", "ls-tree", "--full-tree", "-z", head, "--", path], options);
    const match = /^100(?:644|755) blob ([0-9a-f]{40})\t([^\0]+)\0$/.exec(entry);
    if (!match || match[2] !== path) throw new Error("review_build_input_not_regular");
    const gitBlob = match[1]!;
    const { stdout: sizeText } = await exec("git", ["cat-file", "-s", gitBlob], options);
    const size = Number(sizeText.trim());
    policy.assertInputSize(path, size);
    if (size > bytesLeft) throw new Error("review_build_inputs_too_large");
    const { stdout } = await exec("git", ["cat-file", "blob", gitBlob], {
      ...options, encoding: "buffer", maxBuffer: Math.max(1, size),
    });
    if (stdout.length !== size) throw new Error("review_build_input_size_mismatch");
    const absolute = join(temp, String(manifest.length));
    await writeFile(absolute, stdout, { flag: "wx", mode: 0o600 });
    manifest.push({ path, size, gitBlob, absolute, sha256: createHash("sha256").update(stdout).digest("hex") });
    bytesLeft -= size;
  }
  return manifest;
}

export async function exportReviewBuild(input: {
  exchange: string; revisorRoot: string; pr: RevisorLocalPrSummary; cwd: string;
  profile: ReviewBuildProfile; runId: string;
}): Promise<SavedBuildRequest & { expiresAt: string }> {
  const { exchange, revisorRoot, pr, cwd, profile, runId } = input;
  const head = pr.headSha ?? "";
  if (!SHA.test(head)) throw new Error("review_build_head_missing");
  const moduleUrl = (name: string) => pathToFileURL(join(revisorRoot, "src", "cloud-build", name)).href;
  const policy: RevisorInputPolicy = await import(moduleUrl("input-policy.mjs"));
  const { runCloudBuildCommand } = await import(moduleUrl("command.mjs")) as {
    runCloudBuildCommand(args: string[], deps: {
      stdout: Writable; buildManifest: () => Promise<ManifestInput[]>;
    }): Promise<number | null>;
  };
  const temp = await mkdtemp(join(tmpdir(), "cc-review-build-"));
  let output = "";
  const stdout = new Writable({
    write(chunk: Buffer, _encoding, done) {
      output += chunk.toString("utf8");
      done();
    },
  });
  try {
    const code = await runCloudBuildCommand([
      "cloud-build", "request", "--exchange", exchange, "--repo", cwd,
      "--pr", pr.id, "--number", String(pr.number), "--repository", pr.repository,
      "--head", head, "--run", runId, "--shard", "0/1",
      "--os", profile.os, "--arch", profile.arch, "--toolchain", profile.toolchain,
      ...profile.tests.flatMap(name => ["--test", name]),
      ...profile.inputs.flatMap(path => ["--input", path]),
    ], { stdout, buildManifest: () => snapshotInputs(cwd, head, profile.inputs, temp, policy) });
    if (code !== 0) throw new Error("review_build_export_failed");
    const receipt = z.object({
      requestId: z.string().regex(/^[A-Za-z0-9_-][A-Za-z0-9._-]{0,119}$/),
      expiresAt: z.string().datetime(),
    }).parse(JSON.parse(output));
    return { ...receipt, pullRequest: { repository: pr.repository }, environment: { os: profile.os } };
  } finally {
    stdout.destroy();
    await rm(temp, { recursive: true, force: true });
  }
}
