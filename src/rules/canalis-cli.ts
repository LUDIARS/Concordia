/** Runs the pinned Canalis C++ executable (installed by bootstrap from the verified Release asset). */
import { spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { access, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = fileURLToPath(new URL("../../", import.meta.url));
const MAX_OUTPUT_BYTES = 64 * 1024 * 1024;

/** Thrown when the executable cannot be started; callers treat it as a configuration failure. */
export class CanalisNotInstalled extends Error {}

/** Where bootstrap places the executable for the pinned tag (see scripts/install-canalis.mjs). */
export async function installedCanalisPath(root = repoRoot): Promise<string | null> {
  try {
    const manifest = JSON.parse(await readFile(join(root, "canalis.release.json"), "utf8")) as { tag?: unknown };
    if (typeof manifest.tag !== "string" || !/^v[\w.-]+$/.test(manifest.tag)) return null;
    return join(root, ".cache", "canalis", manifest.tag, process.platform === "win32" ? "canalis.exe" : "canalis");
  } catch {
    return null;
  }
}

/**
 * env CANALIS_BIN overrides the bootstrap-installed executable.
 * Async because it runs on every Notion refresh (tests/runtime-sync-io.test.ts).
 */
export async function canalisExecutable(env: NodeJS.ProcessEnv = process.env, root = repoRoot): Promise<string> {
  const fromEnv = env.CANALIS_BIN?.trim();
  if (fromEnv) return fromEnv;
  const installed = await installedCanalisPath(root);
  if (installed && await access(installed).then(() => true, () => false)) return installed;
  throw new CanalisNotInstalled("Canalis executable is not installed; run the documented bootstrap or set CANALIS_BIN");
}

export interface CanalisRunOptions { timeoutMs: number; env?: NodeJS.ProcessEnv }

/** Spawns without a shell; resolves stdout on exit 0, otherwise rejects with the stderr message. */
export function runCanalis(bin: string, args: readonly string[], options: CanalisRunOptions): Promise<string> {
  return new Promise((resolve, reject) => {
    const child = spawn(bin, [...args], { env: options.env ?? process.env, stdio: ["ignore", "pipe", "pipe"], windowsHide: true });
    const out: Buffer[] = [];
    const err: Buffer[] = [];
    let size = 0;
    let failure: Error | null = null;
    const timer = setTimeout(() => { failure = new Error(`canalis timed out after ${options.timeoutMs} ms`); child.kill(); }, options.timeoutMs);
    child.stdout.on("data", (chunk: Buffer) => {
      size += chunk.length;
      if (size > MAX_OUTPUT_BYTES) { failure = new Error("canalis output exceeded the size limit"); child.kill(); return; }
      out.push(chunk);
    });
    child.stderr.on("data", (chunk: Buffer) => { if (err.length < 64) err.push(chunk); });
    child.on("error", (error: NodeJS.ErrnoException) => {
      clearTimeout(timer);
      reject(error.code === "ENOENT" || error.code === "EACCES"
        ? new CanalisNotInstalled(`Canalis executable could not be started (${error.code}): ${bin}`)
        : error);
    });
    child.on("close", (code) => {
      clearTimeout(timer);
      if (failure) return reject(failure);
      if (code === 0) return resolve(Buffer.concat(out).toString("utf8"));
      reject(new Error(Buffer.concat(err).toString("utf8").trim() || `canalis exited with code ${code}`));
    });
  });
}

/** Writes the config to a private temporary file (passed as @file) so it never appears in the process list. */
export async function withConfigFile<T>(config: unknown, use: (arg: string) => Promise<T>): Promise<T> {
  const path = join(tmpdir(), `concordia-canalis-${randomUUID()}.json`);
  await writeFile(path, JSON.stringify(config), { encoding: "utf8", mode: 0o600 });
  try {
    return await use(`@${path}`);
  } finally {
    await rm(path, { force: true });
  }
}

export function parseJsonLines(stdout: string): unknown[] {
  return stdout.split(/\r?\n/).filter((line) => line.trim()).map((line) => JSON.parse(line) as unknown);
}
