/**
 * 退避先ディレクトリから保存期間を過ぎたファイルを消す (adapter)。
 *
 * ディレクトリが無ければ何もしない (退避がまだ一度も走っていない環境)。1 ファイルずつ消し、
 * 一定数ごとにイベントループへ制御を返す (log-archive は 3,000 個規模になる)。
 * 消せなかったファイルは数えて返し、残りの削除は続ける (次の周期で再び対象になる)。
 *
 * SRP: ディレクトリの読み出しと削除だけ。どれを消すかは expired-files。
 */

import { readdir, stat, unlink } from "node:fs/promises";
import { join } from "node:path";

import { selectExpiredArchiveFiles, type ArchiveDirEntry, type ArchiveFileKind } from "./expired-files.js";

export interface PruneArchiveFilesOptions {
  readonly dir: string;
  readonly kind: ArchiveFileKind;
  readonly cutoffMs: number;
  /** この件数ごとにイベントループへ制御を返す。 */
  readonly yieldEvery?: number;
  readonly yieldToLoop?: () => Promise<void>;
}

export interface PruneArchiveFilesResult {
  readonly scanned: number;
  readonly deleted: number;
  readonly failed: number;
}

const DEFAULT_YIELD_EVERY = 100;
const defaultYield = (): Promise<void> => new Promise<void>((resolve) => { setImmediate(resolve); });

export async function pruneExpiredArchiveFiles(options: PruneArchiveFilesOptions): Promise<PruneArchiveFilesResult> {
  const yieldEvery = options.yieldEvery ?? DEFAULT_YIELD_EVERY;
  const yieldToLoop = options.yieldToLoop ?? defaultYield;
  let names: string[];
  try {
    names = (await readdir(options.dir, { withFileTypes: true }))
      .filter((entry) => entry.isFile())
      .map((entry) => entry.name);
  } catch (error) {
    if ((error as NodeJS.ErrnoException).code === "ENOENT") return { scanned: 0, deleted: 0, failed: 0 };
    throw error;
  }

  const entries: ArchiveDirEntry[] = [];
  for (const [index, name] of names.entries()) {
    try {
      const info = await stat(join(options.dir, name));
      entries.push({ name, isFile: info.isFile(), mtimeMs: info.mtimeMs });
    } catch {
      // 走査中に別経路で消えたファイルは対象外 (消す物が無いだけ)。
    }
    if ((index + 1) % yieldEvery === 0) await yieldToLoop();
  }

  let deleted = 0;
  let failed = 0;
  for (const [index, name] of selectExpiredArchiveFiles(options.kind, entries, options.cutoffMs).entries()) {
    try {
      await unlink(join(options.dir, name));
      deleted += 1;
    } catch (error) {
      if ((error as NodeJS.ErrnoException).code === "ENOENT") continue;
      failed += 1;
    }
    if ((index + 1) % yieldEvery === 0) await yieldToLoop();
  }
  return { scanned: entries.length, deleted, failed };
}
