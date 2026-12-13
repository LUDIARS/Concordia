// Installs the pinned Canalis C++ executable from its GitHub Release asset.
//
// canalis.release.json pins the tag and the sha256 of each platform asset. The download is
// verified against that pinned value (not against the .sha256 file published next to it),
// then unpacked into .cache/canalis/<tag>/. src/rules/canalis-cli.ts runs it from there;
// env CANALIS_BIN overrides both the download and the lookup.

import { createHash } from "node:crypto";
import { execFileSync } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const defaultRoot = join(dirname(fileURLToPath(import.meta.url)), "..");

export function readManifest(root = defaultRoot) {
  return JSON.parse(readFileSync(join(root, "canalis.release.json"), "utf8"));
}

/** Picks the asset for this platform, or explains why none can be installed. */
export function resolveAsset(manifest, platform = process.platform, arch = process.arch) {
  if (typeof manifest.tag !== "string" || !/^v[\w.-]+$/.test(manifest.tag)) {
    return { skip: "canalis.release.json has no valid tag" };
  }
  const asset = manifest.assets?.[`${platform}-${arch}`];
  if (!asset) return { skip: `no Canalis asset is published for ${platform}-${arch}` };
  if (typeof asset.sha256 !== "string" || !/^[a-f0-9]{64}$/.test(asset.sha256)) {
    return { skip: `the sha256 of ${asset.name} is not pinned yet` };
  }
  const repository = manifest.repository ?? "LUDIARS/Canalis";
  return {
    tag: manifest.tag,
    name: asset.name,
    sha256: asset.sha256,
    url: `https://github.com/${repository}/releases/download/${manifest.tag}/${asset.name}`,
    binary: platform === "win32" ? "canalis.exe" : "canalis",
  };
}

/**
 * The tar that can unpack the platform asset. On Windows the asset is a zip: only the bsdtar in
 * System32 reads it, and Git for Windows puts a GNU tar (no zip support) earlier on PATH.
 */
export function tarCommand(platform = process.platform, env = process.env) {
  if (platform !== "win32") return "tar";
  return join(env.SystemRoot || env.windir || "C:/Windows", "System32", "tar.exe");
}

export function sha256Hex(bytes) {
  return createHash("sha256").update(bytes).digest("hex");
}

/**
 * Downloads, verifies and unpacks. Returns the executable path, or null when skipped.
 * deps are injectable for tests: fetch (WHATWG), extract(archive, dir), log(line).
 */
export async function installCanalis({
  root = defaultRoot,
  env = process.env,
  manifest = readManifest(root),
  fetch: fetchImpl = globalThis.fetch,
  extract = (archive, dir) => execFileSync(tarCommand(), ["-xf", archive, "-C", dir], { stdio: "inherit" }),
  log = (line) => process.stdout.write(`${line}\n`),
} = {}) {
  if (env.CANALIS_BIN?.trim()) {
    log(`[canalis] CANALIS_BIN is set (${env.CANALIS_BIN}); skipping the Release download`);
    return null;
  }
  const asset = resolveAsset(manifest);
  if ("skip" in asset) {
    log(`[canalis] ${asset.skip}; Notion refresh stays unavailable until it is installed or CANALIS_BIN is set`);
    return null;
  }
  const installDir = join(root, ".cache", "canalis", asset.tag);
  const binary = join(installDir, asset.binary);
  const stamp = join(installDir, ".sha256");
  if (existsSync(binary) && existsSync(stamp) && readFileSync(stamp, "utf8").trim() === asset.sha256) {
    log(`[canalis] ${asset.tag} is already installed`);
    return binary;
  }
  log(`[canalis] downloading ${asset.url}`);
  const response = await fetchImpl(asset.url, { redirect: "follow" });
  if (!response.ok) throw new Error(`Canalis download failed: HTTP ${response.status} for ${asset.url}`);
  const bytes = Buffer.from(await response.arrayBuffer());
  const actual = sha256Hex(bytes);
  if (actual !== asset.sha256) {
    throw new Error(`Canalis asset sha256 mismatch for ${asset.name}: expected ${asset.sha256}, got ${actual}`);
  }
  // Unpack beside the final directory and swap it in, so a failed unpack never leaves a half install.
  const staging = `${installDir}.partial`;
  rmSync(staging, { recursive: true, force: true });
  mkdirSync(staging, { recursive: true });
  const archive = join(staging, asset.name);
  writeFileSync(archive, bytes);
  extract(archive, staging);
  rmSync(archive, { force: true });
  if (!existsSync(join(staging, asset.binary))) throw new Error(`Canalis asset ${asset.name} has no ${asset.binary}`);
  writeFileSync(join(staging, ".sha256"), `${asset.sha256}\n`);
  rmSync(installDir, { recursive: true, force: true });
  renameSync(staging, installDir);
  log(`[canalis] installed ${asset.tag} to ${installDir}`);
  return binary;
}

if (process.argv[1] && fileURLToPath(import.meta.url) === process.argv[1]) {
  installCanalis().catch((error) => {
    process.stderr.write(`[canalis] ${error instanceof Error ? error.message : String(error)}\n`);
    process.exitCode = 1;
  });
}
