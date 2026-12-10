/**
 * M5 の Cc 側。taskflow_task_state の行を読み、参照 (task_path) を置き換える。
 * 移行で Cc の DB に直接書くのはこの置き換えだけ。Actio 参照へ置き換えるときは、実行時の
 * registerActioReference と同じく actio_task_id も同じ id にそろえる (片方だけだと所有の照合で拒否される)。
 */
import { openExistingDbPort } from "../../db/index.js";
import { inWriteTransaction, queryOne } from "../../db/port/db-port.js";
import type { DbQueryable } from "../../db/port/types.js";
import type { MigrationStateRow } from "../../taskflow/sync-migration-types.js";

export interface LegacyStateAccess {
  currentRow(repoPath: string, taskPath: string): Promise<MigrationStateRow | null>;
  replaceTaskPath(repoPath: string, from: string, to: string, actioTaskId: string | null): Promise<boolean>;
  close(): Promise<void>;
}

/** 旧 md の行は区切りが \ のまま保存されていることがある。どちらの表記でも引く。 */
function storedPaths(taskPath: string): string[] {
  return [...new Set([taskPath, taskPath.replace(/\//g, "\\")])];
}

async function findRow(db: DbQueryable, repoPath: string, taskPath: string): Promise<MigrationStateRow | null> {
  for (const path of storedPaths(taskPath)) {
    const row = await queryOne<MigrationStateRow>(db, `SELECT repo_path, task_path, status, actio_task_id, delegation_run_id, updated_at, subsidiary_id
      FROM taskflow_task_state WHERE repo_path = ? AND task_path = ?`, [repoPath, path]);
    if (row) return row;
  }
  return null;
}

/** 本体の DB へ書くので、 本体の接続と同じく置き換えた旧い値をゼロ埋めする口で開く (spec/data/log-retention.md §6.2)。 */
export function openLegacyState(dbPath: string): LegacyStateAccess {
  const port = openExistingDbPort(dbPath);
  return {
    currentRow: (repoPath, taskPath) => findRow(port, repoPath, taskPath),
    replaceTaskPath: (repoPath, from, to, actioTaskId) => inWriteTransaction(port, async (tx) => {
      const row = await findRow(tx, repoPath, from);
      if (!row) return false;
      if (await queryOne(tx, "SELECT 1 AS present FROM taskflow_task_state WHERE repo_path = ? AND task_path = ?", [repoPath, to])) return false;
      const result = await tx.exec(`UPDATE taskflow_task_state SET task_path = ?, actio_task_id = COALESCE(?, actio_task_id)
        WHERE repo_path = ? AND task_path = ? AND actio_task_id IS NULL`, [to, actioTaskId, repoPath, row.task_path]);
      return result.changes === 1;
    }),
    close: () => port.close(),
  };
}
