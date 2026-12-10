import type { DbQueryable } from "../../db/port/types.js";
import { queryOne } from "../../db/port/db-port.js";
import type { MailSweepData } from "../agent-jobs/quaestor-mail-sweep-data.js";
import type { MailSweepStore } from "./mail-sweep-execution.js";

export function createMailSweepStore(db: DbQueryable): MailSweepStore {
  return {
    reserve: async (key, startedAt) => (await db.exec(
      "INSERT INTO cron_mail_sweeps (dedupe_key, started_at) VALUES (?, ?) ON CONFLICT DO NOTHING", [key, startedAt])).changes === 1,
    read: async (key) => {
      const row = await queryOne<{ started_at: number; result: string | null }>(db,
        "SELECT started_at, result FROM cron_mail_sweeps WHERE dedupe_key = ?", [key]);
      return row ? { startedAt: row.started_at, result: row.result === null ? null : JSON.parse(row.result) as MailSweepData } : null;
    },
    finish: async (key, result) => (await db.exec(
      "UPDATE cron_mail_sweeps SET result = ? WHERE dedupe_key = ? AND result IS NULL", [JSON.stringify(result), key])).changes === 1,
  };
}
