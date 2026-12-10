/**
 * PowerShell 実行の監査ログ。 実行・拒否・ブロックの全要求を 1 行ずつ残す。
 * 出力は保存せず、本文は呼び出し側が「保存してよい形」にしたものだけを受け取る。
 *
 * @implements CC-PSRUN-06
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import type { NumberedMigration } from "./migrator.js";

export const powerShellCommandAuditMigration: NumberedMigration = {
  version: 170,
  name: "powershell-command-audit",
  source: "CC-PSRUN-06 powershell command audit v1",
  up(db) {
    db.exec(`
      CREATE TABLE IF NOT EXISTS powershell_command_audit (
        id TEXT PRIMARY KEY,
        requested_at INTEGER NOT NULL,
        finished_at INTEGER,
        actor_platform TEXT NOT NULL,
        actor_id TEXT NOT NULL,
        route TEXT NOT NULL,
        guild_id TEXT,
        channel_id TEXT,
        message_id TEXT,
        command_text TEXT,
        command_length INTEGER NOT NULL,
        verdict TEXT NOT NULL,
        block_categories TEXT,
        status TEXT NOT NULL,
        exit_code INTEGER,
        duration_ms INTEGER,
        working_dir TEXT
      );
      CREATE INDEX IF NOT EXISTS idx_powershell_command_audit_requested
        ON powershell_command_audit(requested_at DESC);
    `);
  },
};

export type PowerShellAuditVerdict = "allowed" | "blocked" | "denied" | "rejected";
export type PowerShellAuditStatus = "not_run" | "running" | "completed" | "timed_out" | "error";

export interface PowerShellAuditStart {
  actorPlatform: string;
  actorId: string;
  route: string;
  guildId: string | null;
  channelId: string | null;
  messageId: string | null;
  commandText: string | null;
  commandLength: number;
  verdict: PowerShellAuditVerdict;
  blockCategories: readonly string[];
  status: PowerShellAuditStatus;
  workingDir: string | null;
}

export interface PowerShellAuditEntry extends PowerShellAuditStart {
  id: string;
  requestedAt: number;
  finishedAt: number | null;
  exitCode: number | null;
  durationMs: number | null;
}

interface Row {
  id: string; requested_at: number; finished_at: number | null; actor_platform: string; actor_id: string;
  route: string; guild_id: string | null; channel_id: string | null; message_id: string | null;
  command_text: string | null; command_length: number; verdict: PowerShellAuditVerdict;
  block_categories: string | null; status: PowerShellAuditStatus; exit_code: number | null;
  duration_ms: number | null; working_dir: string | null;
}

export function createPowerShellAudit(db: DbQueryable, now: () => number = Date.now) {
  return {
    async record(entry: PowerShellAuditStart): Promise<string> {
      const id = randomUUID();
      const at = now();
      await db.exec(`INSERT INTO powershell_command_audit
        (id, requested_at, finished_at, actor_platform, actor_id, route, guild_id, channel_id, message_id,
         command_text, command_length, verdict, block_categories, status, working_dir)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, [id, at, entry.status === "running" ? null : at, entry.actorPlatform, entry.actorId, entry.route,
          entry.guildId, entry.channelId, entry.messageId, entry.commandText, entry.commandLength, entry.verdict,
          entry.blockCategories.length ? entry.blockCategories.join(",") : null, entry.status, entry.workingDir]);
      return id;
    },
    async finish(id: string, result: { status: PowerShellAuditStatus; exitCode: number | null; durationMs: number | null }): Promise<void> {
      await db.exec(`UPDATE powershell_command_audit
        SET finished_at = ?, status = ?, exit_code = ?, duration_ms = ? WHERE id = ?`, [now(), result.status, result.exitCode, result.durationMs, id]);
    },
    async list(limit: number): Promise<PowerShellAuditEntry[]> {
      const rows = await db.query<Row>(`SELECT * FROM powershell_command_audit
        ORDER BY requested_at DESC, rowid DESC LIMIT ?`, [limit]);
      return rows.map((row) => ({
        id: row.id,
        requestedAt: row.requested_at,
        finishedAt: row.finished_at,
        actorPlatform: row.actor_platform,
        actorId: row.actor_id,
        route: row.route,
        guildId: row.guild_id,
        channelId: row.channel_id,
        messageId: row.message_id,
        commandText: row.command_text,
        commandLength: row.command_length,
        verdict: row.verdict,
        blockCategories: row.block_categories ? row.block_categories.split(",") : [],
        status: row.status,
        exitCode: row.exit_code,
        durationMs: row.duration_ms,
        workingDir: row.working_dir,
      }));
    },
  };
}

export type PowerShellAudit = ReturnType<typeof createPowerShellAudit>;
