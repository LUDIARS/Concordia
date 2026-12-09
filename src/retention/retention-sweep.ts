/**
 * 保存期間を過ぎた本文・ID・退避ファイルを消す 1 周期 (application use case)。
 *
 * DB の更新とファイル削除がイベントループを止めないよう、 DB はチャンクに割って間に制御を
 * 返し、 手順ごとの上限に当たったら残りを次の周期へ回す (spec/data/log-retention.md §6.1)。 1 つのチャンクは
 * 1 文で、 チャンクをまたぐトランザクションは張らない (長いトランザクションを作らない。 spec/design/db-port.md §3)。
 *
 * 1 つの手順が失敗しても他の手順は続ける。 失敗は結果に載せ、 呼び出し側がログへ出す。
 *
 * SRP: 手順の順序と期限の計算だけ。 SQL とファイル操作は ports の先。
 */

import { retentionCutoffMs, type RetentionPolicy } from "./policy.js";
import type { PruneArchiveFilesResult } from "./file-pruner.js";
import type { ArchiveFileKind } from "./expired-files.js";

/** DB の手順 1 つ。 `run` は cutoff より古い対象を最大 `limit` 件消し、 消した件数を返す (DB の口は非同期)。 */
export interface RetentionDbStep {
  readonly name: string;
  readonly days: (policy: RetentionPolicy) => number;
  readonly run: (cutoffMs: number, limit: number) => Promise<number>;
}

/** ファイルの手順 1 つ。 `days` は「ファイルの時刻 (名前か mtime) から何日で消すか」。 */
export interface RetentionFileStep {
  readonly name: string;
  readonly dir: string | null;
  readonly kind: ArchiveFileKind;
  readonly days: (policy: RetentionPolicy) => number;
}

export interface RetentionSweepPorts {
  readonly policy: RetentionPolicy;
  readonly nowMs: () => number;
  readonly pruneArchiveFiles: (input: { dir: string; kind: ArchiveFileKind; cutoffMs: number }) => Promise<PruneArchiveFilesResult>;
  readonly fileSteps: readonly RetentionFileStep[];
  readonly dbSteps: readonly RetentionDbStep[];
  readonly chunkSize?: number;
  readonly maxRowsPerStep?: number;
  readonly yieldToLoop?: () => Promise<void>;
}

export interface RetentionSweepResult {
  readonly files: Readonly<Record<string, PruneArchiveFilesResult>>;
  readonly rows: Readonly<Record<string, { changed: number; truncated: boolean }>>;
  readonly errors: ReadonlyArray<{ step: string; message: string }>;
}

const DEFAULT_CHUNK_SIZE = 500;
const DEFAULT_MAX_ROWS_PER_STEP = 20_000;
const defaultYield = (): Promise<void> => new Promise<void>((resolve) => { setImmediate(resolve); });

/** `step` が 0 を返すか上限に達するまで繰り返す。上限で止めたら truncated。 */
async function repeatChunks(
  step: () => Promise<number>,
  maxRows: number,
  yieldToLoop: () => Promise<void>,
): Promise<{ changed: number; truncated: boolean }> {
  let changed = 0;
  for (;;) {
    if (changed >= maxRows) return { changed, truncated: true };
    const n = await step();
    changed += n;
    if (n === 0) return { changed, truncated: false };
    await yieldToLoop();
  }
}

export async function runRetentionSweep(ports: RetentionSweepPorts): Promise<RetentionSweepResult> {
  const now = ports.nowMs();
  const chunk = ports.chunkSize ?? DEFAULT_CHUNK_SIZE;
  const maxRows = ports.maxRowsPerStep ?? DEFAULT_MAX_ROWS_PER_STEP;
  const yieldToLoop = ports.yieldToLoop ?? defaultYield;
  const errors: Array<{ step: string; message: string }> = [];
  const files: Record<string, PruneArchiveFilesResult> = {};
  const rows: Record<string, { changed: number; truncated: boolean }> = {};

  for (const step of ports.fileSteps) {
    if (!step.dir) continue;
    try {
      files[step.name] = await ports.pruneArchiveFiles({
        dir: step.dir, kind: step.kind, cutoffMs: retentionCutoffMs(now, step.days(ports.policy)),
      });
    } catch (error) {
      errors.push({ step: step.name, message: (error as Error).message });
    }
  }

  for (const step of ports.dbSteps) {
    const cutoffMs = retentionCutoffMs(now, step.days(ports.policy));
    try {
      rows[step.name] = await repeatChunks(() => step.run(cutoffMs, chunk), maxRows, yieldToLoop);
    } catch (error) {
      errors.push({ step: step.name, message: (error as Error).message });
    }
  }

  return { files, rows, errors };
}
