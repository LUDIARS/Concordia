import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface InjectHistoryVersion {
  version_id: number;
  target_id: string;
  parent_version_id: number | null;
  revision: string;
  content: string;
  actor: string;
  change_kind: string;
  created_at: number;
  operation_id: string | null;
}

export interface InjectFileOperation {
  operation_id: string;
  target_id: string;
  parent_version_id: number;
  expected_revision: string;
  desired_revision: string;
  content: string;
  actor: string;
  change_kind: string;
  created_at: number;
  status: "pending" | "applied" | "failed" | "uncertain" | "resolved";
  failure_reason: string | null;
}

/** Append-only effective versions and a separate recoverable file-operation journal. */
export class MajorInjectHistoryRepo {
  constructor(private readonly db: DbQueryable) {}

  latest(targetId: string): Promise<InjectHistoryVersion | null> {
    return queryOne<InjectHistoryVersion>(this.db, `SELECT * FROM major_inject_history WHERE target_id = ? ORDER BY version_id DESC LIMIT 1`, [targetId]);
  }

  version(targetId: string, versionId: number): Promise<InjectHistoryVersion | null> {
    return queryOne<InjectHistoryVersion>(this.db, `SELECT * FROM major_inject_history WHERE target_id = ? AND version_id = ?`, [targetId, versionId]);
  }

  list(targetId: string, before: number | null, limit: number): Promise<InjectHistoryVersion[]> {
    return this.db.query<InjectHistoryVersion>(`SELECT * FROM major_inject_history WHERE target_id = ? AND (CAST(? AS TEXT) IS NULL OR version_id < ?)
      ORDER BY version_id DESC LIMIT ?`, [targetId, before, before, limit]);
  }

  async append(input: Omit<InjectHistoryVersion, "version_id">): Promise<InjectHistoryVersion> {
    const row = await queryOne<InjectHistoryVersion>(this.db, `INSERT INTO major_inject_history
      (target_id, parent_version_id, revision, content, actor, change_kind, created_at, operation_id)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?) RETURNING *`, [input.target_id, input.parent_version_id, input.revision,
      input.content, input.actor, input.change_kind, input.created_at, input.operation_id]);
    return row!;
  }

  async ensureBaseline(targetId: string, content: string, revision: string): Promise<InjectHistoryVersion> {
    return await this.latest(targetId) ?? await this.append({ target_id: targetId, parent_version_id: null,
      revision, content, actor: "unknown", change_kind: "baseline", created_at: Date.now(), operation_id: null });
  }

  pending(targetId: string): Promise<InjectFileOperation | null> {
    return queryOne<InjectFileOperation>(this.db, `SELECT * FROM major_inject_file_ops WHERE target_id = ? AND status IN ('pending', 'uncertain')
      ORDER BY created_at DESC LIMIT 1`, [targetId]);
  }

  operation(operationId: string): Promise<InjectFileOperation | null> {
    return queryOne<InjectFileOperation>(this.db, `SELECT * FROM major_inject_file_ops WHERE operation_id = ?`, [operationId]);
  }

  async addOperation(input: Omit<InjectFileOperation, "status" | "failure_reason">): Promise<void> {
    await this.db.exec(`INSERT INTO major_inject_file_ops
      (operation_id, target_id, parent_version_id, expected_revision, desired_revision, content, actor,
       change_kind, created_at, status, failure_reason) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', NULL)`,
      [input.operation_id, input.target_id, input.parent_version_id, input.expected_revision,
        input.desired_revision, input.content, input.actor, input.change_kind, input.created_at]);
  }

  async setOperationStatus(operationId: string, status: InjectFileOperation["status"], reason: string | null = null): Promise<void> {
    await this.db.exec(`UPDATE major_inject_file_ops SET status = ?, failure_reason = ? WHERE operation_id = ?`, [status, reason, operationId]);
  }
}
