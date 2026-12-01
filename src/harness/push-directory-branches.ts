/**
 * `git -C <path> push` の checkout の現在ブランチを読む。読み取りだけで、状態は変えない。
 *
 * 述語は純関数なので、action を組み立てる側 (Cc の gate と supervisor-cli) がここを呼ぶ。
 * Cc が使えないときも動くよう、Node 標準ライブラリだけを使う。
 *
 * @implements SPEC-HARNESS-MAIN-PUSH
 */

import { execFile } from "node:child_process";
import { homedir } from "node:os";
import { resolve } from "node:path";
import { promisify } from "node:util";
import { findGitPushes } from "./git-push-invocations.js";

const run = promisify(execFile);
/** 1 コマンドで読む checkout の上限。超えた分は cwd のブランチで判定される。 */
const MAX_DIRECTORIES = 8;

export type CurrentBranchReader = (checkout: string) => Promise<string>;

const gitCurrentBranch: CurrentBranchReader = async (checkout) => (await run("git", ["-C", checkout, "branch", "--show-current"], {
  encoding: "utf8", windowsHide: true, timeout: 3000,
})).stdout.trim();

/** コマンドに書かれたパスを実パスへ。シェルの展開が要るものと基点の無い相対パスは null。 */
export function resolvePushDirectory(directory: string, cwd: string | undefined, platform: NodeJS.Platform = process.platform): string | null {
  if (!directory || /[$`%*?]/.test(directory)) return null;
  let path = directory;
  if (path === "~" || /^~[\\/]/.test(path)) path = `${homedir()}${path.slice(1)}`;
  // Git Bash の `/e/work` は Windows の git へそのまま渡せない。
  else if (platform === "win32") path = path.replace(/^\/([A-Za-z])(?=\/|$)/, "$1:");
  if (/^(?:[A-Za-z]:[\\/]|[\\/])/.test(path)) return resolve(path);
  if (/^[A-Za-z]:/.test(path)) return /^[A-Za-z]:$/.test(path) ? `${path}/` : null;
  return cwd ? resolve(cwd, path) : null;
}

/** `git -C` の指定 (コマンドに書かれた表記) ごとの現在ブランチ。読めない指定は載せない。 */
export async function readPushDirectoryBranches(
  command: string | undefined,
  cwd: string | undefined,
  readBranch: CurrentBranchReader = gitCurrentBranch,
): Promise<Record<string, string> | undefined> {
  if (!command) return undefined;
  const directories = [...new Set(findGitPushes(command).flatMap((push) => push.directory ?? []))].slice(0, MAX_DIRECTORIES);
  const entries = await Promise.all(directories.map(async (directory): Promise<Array<[string, string]>> => {
    const path = resolvePushDirectory(directory, cwd);
    if (path === null) return [];
    try {
      return [[directory, await readBranch(path)]];
    } catch {
      // 存在しない・git 管理外の指定。載せなければ cwd のブランチで判定され、緩くならない。
      return [];
    }
  }));
  const resolved = entries.flat();
  return resolved.length > 0 ? Object.fromEntries(resolved) : undefined;
}
