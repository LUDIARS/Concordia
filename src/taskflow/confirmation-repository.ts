import { randomUUID } from "node:crypto";
import { queryOne } from "../db/port/db-port.js";
import { lazySchema, execStatements } from "../db/port/lazy-schema.js";
import type { DbQueryable } from "../db/port/types.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import type { ConfirmationChoice, ConfirmationDecision, ConfirmationOutcome } from "./confirmation-policy.js";
import type { TriageTarget } from "./triage-policy.js";

export const CONFIRMATION_PAGE_SIZE = 25;

export interface ConfirmationProject {
  name: string;
  bindingKey: string;
  error?: "timeout" | "unavailable";
  items: Array<TriageTarget & { prs: string[] }>;
}

type Selection = { taskId: string; revision: string } & ConfirmationChoice;
type Job = { id: string; actor: string; at: number; bindingKey: string; taskId: string; title: string; revision: string }
  & ConfirmationChoice;
type Item = { taskId: string; title: string; revision: string; prs: string; outcome: string | null; decisionId: string | null;
  action: string | null; note: string | null; actor: string | null; at: number | null };

/** 確認チェックシートの表。 TriageRepository の schema が一緒に用意する (日次の保存を同じトランザクションで行うため)。 */
export const CONFIRMATION_SCHEMA: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS actio_checksheet_days (
    day TEXT PRIMARY KEY, discovery_failed INTEGER NOT NULL
  )`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_projects (
    id INTEGER PRIMARY KEY, day TEXT NOT NULL, name TEXT NOT NULL, binding_key TEXT NOT NULL, error TEXT
  )`,
  `CREATE INDEX IF NOT EXISTS actio_checksheet_projects_day ON actio_checksheet_projects (day)`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_items (
    project INTEGER NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL, title TEXT NOT NULL, prs TEXT NOT NULL,
    PRIMARY KEY (project, task_id)
  )`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_decisions (
    id TEXT PRIMARY KEY, task_id TEXT NOT NULL, revision TEXT NOT NULL, project INTEGER NOT NULL,
    action TEXT NOT NULL, note TEXT NOT NULL, actor TEXT NOT NULL, at INTEGER NOT NULL, outcome TEXT NOT NULL,
    UNIQUE (task_id, revision)
  )`,
  `CREATE INDEX IF NOT EXISTS actio_checksheet_queue ON actio_checksheet_decisions (outcome, at)`,
];

export class ConfirmationRepository {
  private readonly schema: () => Promise<void>;

  /** `schema` は表を用意する関数 (TriageRepository と共有。 トランザクション内では何もしない)。 */
  constructor(private readonly db: DbQueryable, schema?: () => Promise<void>) {
    this.schema = schema ?? lazySchema(db, (d) => execStatements(d, CONFIRMATION_SCHEMA));
  }

  /** Called in the transaction that publishes the daily triage snapshot. */
  async save(day: string, discoveryFailed: boolean, projects: readonly ConfirmationProject[]): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT INTO actio_checksheet_days VALUES (?, ?)", [day, Number(discoveryFailed)]);
    for (const { name, bindingKey, error, items } of projects) {
      const inserted = await queryOne<{ id: number }>(this.db,
        "INSERT INTO actio_checksheet_projects (day, name, binding_key, error) VALUES (?, ?, ?, ?) RETURNING id",
        [day, name, bindingKey, error ?? null]);
      for (const item of items) {
        await this.db.exec("INSERT INTO actio_checksheet_items VALUES (?, ?, ?, ?, ?)",
          [inserted!.id, item.id, item.revision, item.title, JSON.stringify(item.prs)]);
      }
    }
  }

  async day(date: string): Promise<{ discoveryFailed: boolean } | null> {
    await this.schema();
    const row = await queryOne<{ discovery_failed: number }>(this.db, "SELECT discovery_failed FROM actio_checksheet_days WHERE day = ?", [date]);
    return row ? { discoveryFailed: row.discovery_failed === 1 } : null;
  }

  async projects(day: string, active: ReadonlySet<string>) {
    await this.schema();
    return await this.db.query<{ id: number; name: string; error: ConfirmationProject["error"] | null; total: number; unknown: number; queued: number }>(`
      SELECT p.id, p.name, p.error, COUNT(i.task_id) AS total,
        COUNT(CASE WHEN d.outcome = 'unknown' OR (d.outcome = 'applying' AND running.value IS NULL) THEN 1 END) AS unknown,
        COUNT(CASE WHEN d.outcome = 'queued' OR running.value IS NOT NULL THEN 1 END) AS queued
      FROM actio_checksheet_projects p
      LEFT JOIN actio_checksheet_items i ON i.project = p.id
      LEFT JOIN actio_checksheet_decisions d ON d.id = (${decisionForItem})
      LEFT JOIN json_each(?) running ON running.value = d.id AND d.outcome = 'applying'
      WHERE p.day = ?
      GROUP BY p.id ORDER BY p.name, p.id
    `, [JSON.stringify([...active]), day]);
  }

  async page(day: string, project: number, page: number, active: ReadonlySet<string>) {
    await this.schema();
    if (!await queryOne(this.db, "SELECT 1 FROM actio_checksheet_projects WHERE id = ? AND day = ?", [project, day])) return null;
    const rows = await this.db.query<Item>(`
      SELECT i.task_id AS taskId, i.title, i.revision, i.prs,
        d.outcome, d.id AS decisionId, d.action, d.note, d.actor, d.at
      FROM actio_checksheet_items i
      LEFT JOIN actio_checksheet_decisions d ON d.id = (${decisionForItem})
      WHERE i.project = ? ORDER BY i.task_id LIMIT ? OFFSET ?
    `, [project, CONFIRMATION_PAGE_SIZE, page * CONFIRMATION_PAGE_SIZE]);
    return rows.map(row => ({ ...row, prs: JSON.parse(row.prs) as string[],
      outcome: row.outcome === "applying" ? (row.decisionId && active.has(row.decisionId) ? "queued" : "unknown") : row.outcome }));
  }

  async submit(day: string, project: number, selections: readonly Selection[], actor: string, at: number): Promise<number> {
    await this.schema();
    return await inWriteTransaction(this.db, async (tx) => {
      let accepted = 0;
      for (const selection of selections) {
        accepted += (await tx.exec(`
          INSERT OR IGNORE INTO actio_checksheet_decisions
          SELECT ?, i.task_id, i.revision, i.project, ?, ?, ?, ?, 'queued'
          FROM actio_checksheet_items i JOIN actio_checksheet_projects p ON p.id = i.project
          WHERE p.day = ? AND i.project = ? AND i.task_id = ? AND i.revision = ?
            AND NOT EXISTS (SELECT 1 FROM actio_checksheet_decisions d WHERE d.task_id = i.task_id
              AND d.outcome IN ('queued', 'applying', 'unknown', 'done'))
        `, [randomUUID(), selection.action, selection.note, actor, at, day, project, selection.taskId, selection.revision])).changes;
      }
      return accepted;
    });
  }

  async queued(): Promise<Job[]> {
    await this.schema();
    return await this.db.query<Job>(`
      SELECT d.id, d.action, d.note, d.actor, d.at, i.task_id AS taskId, i.title, i.revision, p.binding_key AS bindingKey
      FROM actio_checksheet_decisions d
      JOIN actio_checksheet_items i ON i.task_id = d.task_id AND i.project = d.project
      JOIN actio_checksheet_projects p ON p.id = d.project WHERE d.outcome = 'queued' ORDER BY d.at, d.rowid LIMIT 4
    `);
  }

  async claim(id: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE actio_checksheet_decisions SET outcome = 'applying' WHERE id = ? AND outcome = 'queued'", [id])).changes === 1;
  }

  async finish(id: ConfirmationDecision["id"], outcome: ConfirmationOutcome): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE actio_checksheet_decisions SET outcome = ? WHERE id = ? AND outcome = 'applying'", [outcome, id]);
  }
}

// An unresolved operation on an older revision blocks further writes to the same task.
const decisionForItem = `SELECT matching.id FROM actio_checksheet_decisions matching
  WHERE matching.task_id = i.task_id AND (matching.revision = i.revision OR matching.outcome IN ('applying', 'unknown', 'done', 'queued'))
  ORDER BY matching.at DESC, matching.rowid DESC LIMIT 1`;

export type ConfirmationSelection = Selection;
