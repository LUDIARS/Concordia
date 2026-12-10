import { randomUUID } from "node:crypto";
import type { DbQueryable } from "../db/port/types.js";
import { queryOne, inWriteTransaction } from "../db/port/db-port.js";
import type { CcTaskInput, CcTaskPatch, CcTaskRow, CcTaskSyncState } from "./types.js";

/** @implements spec/feature/cc-task-fallback.md */
export class CcTaskRepository {
  constructor(private readonly db: DbQueryable) {}

  async create(input: CcTaskInput, now = Date.now()): Promise<{ task: CcTaskRow; created: boolean }> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new CcTaskRepository(tx);
      const sourceKey = input.source_key?.trim() || null;
      if (sourceKey) {
        const existing = await repo.findBySourceKey(sourceKey);
        if (existing) return { task: existing, created: false };
      }
      const id = randomUUID();
      await tx.exec(`
        INSERT INTO cc_tasks(
          id, source_key, title, details, status, kind, creator_type, category, due_at,
          actio_sync_state, created_at, updated_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?)
      `, [id, sourceKey, input.title.trim(), input.details ?? null, input.status ?? "open",
        input.kind ?? "task", input.creator_type ?? "human", input.category ?? null,
        input.due_at ?? null, now, now]);
      return { task: (await repo.find(id))!, created: true };
    });
  }

  async find(id: string): Promise<CcTaskRow | null> {
    return (await queryOne<CcTaskRow>(this.db, "SELECT * FROM cc_tasks WHERE id = ?", [id])) ?? null;
  }

  async findBySourceKey(sourceKey: string): Promise<CcTaskRow | null> {
    return (await queryOne<CcTaskRow>(this.db, "SELECT * FROM cc_tasks WHERE source_key = ?", [sourceKey])) ?? null;
  }

  async list(input: { status?: string; syncState?: string } = {}): Promise<CcTaskRow[]> {
    return await this.db.query<CcTaskRow>(`
      SELECT * FROM cc_tasks
      WHERE (CAST(? AS TEXT) IS NULL OR status = ?) AND (CAST(? AS TEXT) IS NULL OR actio_sync_state = ?)
      ORDER BY created_at DESC
    `, [input.status ?? null, input.status ?? null, input.syncState ?? null, input.syncState ?? null]);
  }

  async update(id: string, patch: CcTaskPatch, now = Date.now()): Promise<CcTaskRow | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new CcTaskRepository(tx);
      const current = await repo.find(id);
      if (!current) return null;
      const title = patch.title === undefined ? current.title : patch.title.trim();
      // A POST may have reached Actio while a local PATCH is accepted. Preserve that uncertainty
      // until pluginRef reconciliation; lookup/update work can safely return to pending.
      const hasUnknownCreateOutcome = current.actio_sync_state === "creating"
        || current.actio_sync_state === "unknown";
      const nextSyncState: CcTaskSyncState = hasUnknownCreateOutcome ? "unknown" : "pending";
      const updatedAt = Math.max(now, current.updated_at + 1);
      await tx.exec(`
        UPDATE cc_tasks SET title = ?, details = ?, status = ?, kind = ?, creator_type = ?,
          category = ?, due_at = ?, actio_sync_state = ?, actio_sync_error = NULL,
          updated_at = ? WHERE id = ?
      `, [title,
        patch.details === undefined ? current.details : patch.details,
        patch.status ?? current.status,
        patch.kind ?? current.kind,
        patch.creator_type ?? current.creator_type,
        patch.category === undefined ? current.category : patch.category,
        patch.due_at === undefined ? current.due_at : patch.due_at,
        nextSyncState,
        updatedAt,
        id]);
      return await repo.find(id);
    });
  }

  async nextForSync(): Promise<CcTaskRow | null> {
    return (await queryOne<CcTaskRow>(this.db, `
      SELECT * FROM cc_tasks WHERE actio_sync_state IN ('pending', 'unknown')
      ORDER BY CASE actio_sync_state WHEN 'pending' THEN 0 ELSE 1 END, updated_at ASC LIMIT 1
    `)) ?? null;
  }

  async claim(id: string): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE cc_tasks SET actio_sync_state = 'checking', actio_sync_error = NULL
      WHERE id = ? AND actio_sync_state = 'pending'
    `, [id])).changes === 1;
  }

  async beginCreate(id: string): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE cc_tasks SET actio_sync_state = 'creating'
      WHERE id = ? AND actio_sync_state = 'checking'
    `, [id])).changes === 1;
  }

  async recoverInterruptedClaims(): Promise<number> {
    const checking = (await this.db.exec(`
      UPDATE cc_tasks SET actio_sync_state = 'pending',
        actio_sync_error = 'Concordia stopped while checking Actio'
      WHERE actio_sync_state = 'checking'
    `)).changes;
    const creating = (await this.db.exec(`
      UPDATE cc_tasks SET actio_sync_state = 'unknown',
        actio_sync_error = 'Concordia stopped while Actio creation outcome was unknown'
      WHERE actio_sync_state = 'creating'
    `)).changes;
    return checking + creating;
  }

  async setSync(
    id: string,
    expectedState: CcTaskSyncState,
    state: CcTaskSyncState,
    input: { actioTaskId?: string | null; error?: string | null; expectedUpdatedAt?: number } = {},
  ): Promise<boolean> {
    const updatedAt = input.expectedUpdatedAt === undefined
      ? Date.now()
      : Math.max(Date.now(), input.expectedUpdatedAt + 1);
    return (await this.db.exec(`
      UPDATE cc_tasks SET actio_task_id = COALESCE(?, actio_task_id), actio_sync_state = ?,
        actio_sync_error = ?, updated_at = ?
      WHERE id = ? AND actio_sync_state = ? AND (CAST(? AS TEXT) IS NULL OR updated_at = ?)
    `, [input.actioTaskId ?? null,
      state,
      input.error ?? null,
      updatedAt,
      id,
      expectedState,
      input.expectedUpdatedAt ?? null,
      input.expectedUpdatedAt ?? null])).changes === 1;
  }
}
