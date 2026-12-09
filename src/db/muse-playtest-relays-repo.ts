/**
 * Muse の試遊結果の中継台帳 (muse_playtest_relays) の保存口。 状態遷移はすべて条件付き UPDATE で、
 * 外れたら false を返す (呼び手が今の行を読み直す)。
 *
 * @implements spec/feature/playtest-review-notify.md — Muse の結果の中継
 */

import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import type { AnnounceState, VoluptasState } from "../playtest-review/muse-relay-policy.js";

export interface MusePlaytestRelayRow {
  instruction_id: string;
  run_id: string | null;
  finished_at: string;
  review_json: string | null;
  voluptas_state: VoluptasState;
  voluptas_id: string | null;
  announce_state: AnnounceState;
  announce_result: string | null;
  error: string | null;
  attempts: number;
  next_attempt_at: number | null;
  created_at: number;
  updated_at: number;
}

export interface NewRelay {
  instructionId: string;
  runId: string | null;
  finishedAt: string;
  reviewJson: string | null;
  voluptasState: VoluptasState;
  announceState: AnnounceState;
  error: string | null;
}

export interface MusePlaytestRelayStore {
  /** 初めての指令なら true。 既に載っていれば何もしない (CC-MUSE-RELAY-INV-01)。 */
  insertIfAbsent(row: NewRelay, now: number): Promise<boolean>;
  find(instructionId: string): Promise<MusePlaytestRelayRow | null>;
  findMany(instructionIds: readonly string[]): Promise<MusePlaytestRelayRow[]>;
  /** 保存の試みの結果を書く。 voluptas_state が pending のときだけ。 */
  recordSave(instructionId: string, next: { state: VoluptasState; voluptasId: string | null; error: string | null; attempts: number; nextAttemptAt: number | null }, now: number): Promise<boolean>;
  /** 告知を送り始める印を付ける。 announce_state が pending のときだけ (二重告知の止め、CC-MUSE-RELAY-INV-04)。 */
  beginAnnounce(instructionId: string, now: number): Promise<boolean>;
  /** 告知の結果を書く。 announce_state が announcing のときだけ。 */
  finishAnnounce(instructionId: string, next: { state: AnnounceState; result: string | null; error: string | null }, now: number): Promise<boolean>;
  /** 告知の途中で止まった行 (announcing のまま) を結果不明の failed にして返す。 起動時に呼ぶ。 */
  abandonAnnouncing(error: string, now: number): Promise<MusePlaytestRelayRow[]>;
  /** 進められる行 (保存の再試行の時刻が来た / 保存が確定して告知が未着手)。 */
  listDue(now: number, limit: number): Promise<MusePlaytestRelayRow[]>;
}

export class SqliteMusePlaytestRelayStore implements MusePlaytestRelayStore {
  constructor(private readonly db: DbQueryable) {}

  async insertIfAbsent(row: NewRelay, now: number): Promise<boolean> {
    const result = await this.db.exec(`INSERT INTO muse_playtest_relays
      (instruction_id, run_id, finished_at, review_json, voluptas_state, announce_state, error, attempts, next_attempt_at, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, 0, NULL, ?, ?)
      ON CONFLICT(instruction_id) DO NOTHING`,
      [row.instructionId, row.runId, row.finishedAt, row.reviewJson, row.voluptasState, row.announceState, row.error, now, now]);
    return result.changes === 1;
  }

  async find(instructionId: string): Promise<MusePlaytestRelayRow | null> {
    return await queryOne<MusePlaytestRelayRow>(this.db, "SELECT * FROM muse_playtest_relays WHERE instruction_id = ?", [instructionId]);
  }

  async findMany(instructionIds: readonly string[]): Promise<MusePlaytestRelayRow[]> {
    if (instructionIds.length === 0) return [];
    const marks = instructionIds.map(() => "?").join(", ");
    return await this.db.query<MusePlaytestRelayRow>(`SELECT * FROM muse_playtest_relays WHERE instruction_id IN (${marks})`, [...instructionIds]);
  }

  async recordSave(instructionId: string, next: { state: VoluptasState; voluptasId: string | null; error: string | null; attempts: number; nextAttemptAt: number | null }, now: number): Promise<boolean> {
    const result = await this.db.exec(`UPDATE muse_playtest_relays
      SET voluptas_state = ?, voluptas_id = ?, error = ?, attempts = ?, next_attempt_at = ?, updated_at = ?
      WHERE instruction_id = ? AND voluptas_state = 'pending'`,
      [next.state, next.voluptasId, next.error, next.attempts, next.nextAttemptAt, now, instructionId]);
    return result.changes === 1;
  }

  async beginAnnounce(instructionId: string, now: number): Promise<boolean> {
    const result = await this.db.exec(`UPDATE muse_playtest_relays SET announce_state = 'announcing', updated_at = ?
      WHERE instruction_id = ? AND announce_state = 'pending' AND voluptas_state <> 'pending'`,
      [now, instructionId]);
    return result.changes === 1;
  }

  async finishAnnounce(instructionId: string, next: { state: AnnounceState; result: string | null; error: string | null }, now: number): Promise<boolean> {
    const result = await this.db.exec(`UPDATE muse_playtest_relays SET announce_state = ?, announce_result = ?, error = COALESCE(?, error), updated_at = ?
      WHERE instruction_id = ? AND announce_state = 'announcing'`,
      [next.state, next.result, next.error, now, instructionId]);
    return result.changes === 1;
  }

  async abandonAnnouncing(error: string, now: number): Promise<MusePlaytestRelayRow[]> {
    return await inWriteTransaction(this.db, async (tx) => {
      const rows = await tx.query<MusePlaytestRelayRow>("SELECT * FROM muse_playtest_relays WHERE announce_state = 'announcing'");
      for (const row of rows) {
        await tx.exec(`UPDATE muse_playtest_relays SET announce_state = 'failed', error = ?, updated_at = ?
          WHERE instruction_id = ? AND announce_state = 'announcing'`, [error, now, row.instruction_id]);
      }
      return rows.map((row) => ({ ...row, announce_state: "failed" as const, error, updated_at: now }));
    });
  }

  async listDue(now: number, limit: number): Promise<MusePlaytestRelayRow[]> {
    return await this.db.query<MusePlaytestRelayRow>(`SELECT * FROM muse_playtest_relays
      WHERE (voluptas_state = 'pending' AND (next_attempt_at IS NULL OR next_attempt_at <= ?))
         OR (voluptas_state <> 'pending' AND announce_state = 'pending')
      ORDER BY created_at LIMIT ?`, [now, limit]);
  }
}
