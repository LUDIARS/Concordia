import { createHash } from "node:crypto";
import { z } from "zod";

import { queryOne } from "../db/port/db-port.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import { openObservationDb } from "./observation-db.js";
import { answerObservation, applyObservation, initialObservation, type ObservationEvent, type ObservationState } from "./state.js";

const Id = z.string().regex(/^[A-Za-z0-9_-]{1,100}$/);
export interface ObservedRun { target: string; attempt: string; state: ObservationState; revision: number }
interface Row { target: string; attempt: string; state: string; revision: number; body_cleared_at: number | null }

/** 本文を残しておく run の上限 (画像の量の上限。 本文を空にした run は数えない)。 */
export const OBSERVATION_RUN_CAPACITY = 200;

function observed(row: Row): ObservedRun {
  return { target: row.target, attempt: row.attempt, state: JSON.parse(row.state) as ObservationState, revision: Number(row.revision) };
}

async function readRow(db: DbQueryable, target: string, attempt: string): Promise<Row | null> {
  return queryOne<Row>(db,
    "SELECT target, attempt, state, revision, body_cleared_at FROM observation_runs WHERE target = ? AND attempt = ?", [target, attempt]);
}

/** Dedicated observation database shared by the receiver and the Discord adapter.
 * No Actio, submission or artifact state is written here. The database is reached through the
 * asynchronous DB port (spec/design/db-port.md); tables come from the ledgered migrations in observation-db.ts.
 *
 * Retention (spec/data/log-retention.md §8.1): bodies are cleared 30 days after the last receipt or answer,
 * previews 7 days after delivery, and rows (with the answerer's Discord ID) after 180 days. A run whose
 * bodies were cleared accepts no further events or answers and no longer counts toward the capacity.
 */
export class ObservationStore {
  private constructor(private readonly db: DbPort) {}

  /** 開く (書き込みなら migration も当てる)。 読み取り専用はファイルが無ければ投げる。 */
  static async open(root: string, readOnly = false): Promise<ObservationStore> {
    return new ObservationStore(await openObservationDb(root, { readOnly }));
  }

  close(): Promise<void> { return this.db.close(); }

  async get(target: string, attempt: string): Promise<ObservedRun | null> {
    Id.parse(target); Id.parse(attempt);
    const row = await readRow(this.db, target, attempt);
    return row ? observed(row) : null;
  }

  /** 配達の対象 (本文を空にしていない run)。 新しい順。 */
  async list(): Promise<ObservedRun[]> {
    const rows = await this.db.query<Row>(
      `SELECT target, attempt, state, revision, body_cleared_at FROM observation_runs
        WHERE body_cleared_at IS NULL ORDER BY updated_at DESC, target, attempt LIMIT ${OBSERVATION_RUN_CAPACITY}`);
    return rows.map(observed);
  }

  receive(target: string, attempt: string, event: unknown, now: number): Promise<ObservedRun> {
    Id.parse(target); Id.parse(attempt);
    // 上限の数え方と連番の確かめを、 書き込みのロックを先に取って直列にする (SQLite の BEGIN IMMEDIATE)。
    return this.db.transaction(async (tx) => {
      const row = await readRow(tx, target, attempt);
      if (row?.body_cleared_at != null) throw new Error("observation_expired");
      const current = row ? observed(row) : null;
      if (!current) {
        const held = await queryOne<{ total: number }>(tx, "SELECT count(*) AS total FROM observation_runs WHERE body_cleared_at IS NULL");
        if (Number(held?.total ?? 0) >= OBSERVATION_RUN_CAPACITY) throw new Error("observation_run_capacity_reached");
      }
      const state = applyObservation(current?.state ?? initialObservation(), event, now);
      if (state.lastEvent?.kind === "preview"
        && !await queryOne(tx, "SELECT 1 AS present FROM observation_previews WHERE target = ? AND attempt = ? AND id = ?",
          [target, attempt, state.lastEvent.previewId!]))
        throw new Error("observation_preview_missing");
      if (current && state === current.state) return current;
      const revision = (current?.revision ?? 0) + 1;
      await tx.exec("INSERT INTO observation_events (target, attempt, sequence, event) VALUES (?, ?, ?, ?)",
        [target, attempt, state.lastEvent!.sequence, JSON.stringify(state.lastEvent)]);
      await tx.exec(`INSERT INTO observation_runs (target, attempt, state, revision, updated_at) VALUES (?, ?, ?, ?, ?)
        ON CONFLICT(target, attempt) DO UPDATE SET state = excluded.state, revision = excluded.revision, updated_at = excluded.updated_at`,
        [target, attempt, JSON.stringify(state), revision, now]);
      return { target, attempt, state, revision };
    }, { mode: "write" });
  }

  async events(target: string, attempt: string, after: number): Promise<ObservationEvent[]> {
    const rows = await this.db.query<{ event: string }>(
      "SELECT event FROM observation_events WHERE target = ? AND attempt = ? AND sequence > ? ORDER BY sequence LIMIT 20",
      [target, attempt, after]);
    return rows.map(row => JSON.parse(row.event) as ObservationEvent);
  }

  answer(target: string, attempt: string, question: string, text: string, author: string, now: number): Promise<ObservedRun> {
    return this.db.transaction(async (tx) => {
      const row = await readRow(tx, target, attempt);
      if (!row) throw new Error("observation_not_found");
      if (row.body_cleared_at != null) throw new Error("observation_expired");
      const current = observed(row);
      const state = answerObservation(current.state, question, text, author, now);
      const revision = current.revision + 1;
      await tx.exec("UPDATE observation_runs SET state = ?, revision = ?, updated_at = ? WHERE target = ? AND attempt = ?",
        [JSON.stringify(state), revision, now, target, attempt]);
      return { target, attempt, state, revision };
    }, { mode: "write" });
  }

  async savePreview(target: string, attempt: string, id: string, bytes: Buffer, now: number = Date.now()): Promise<void> {
    Id.parse(target); Id.parse(attempt); Id.parse(id);
    if (!bytes.length || bytes.length > 8 * 1024 * 1024) throw new Error("preview_size_invalid");
    const png = bytes.length >= 33 && bytes.subarray(0, 8).equals(Buffer.from([137,80,78,71,13,10,26,10]))
      && bytes.toString("ascii", 12, 16) === "IHDR";
    const jpeg = bytes.length >= 4 && bytes[0] === 255 && bytes[1] === 216 && bytes.at(-2) === 255 && bytes.at(-1) === 217;
    if (!png && !jpeg) throw new Error("preview_format_invalid");
    const sha = createHash("sha256").update(bytes).digest("hex");
    await this.db.transaction(async (tx) => {
      const prior = await queryOne<{ sha: string }>(tx, "SELECT sha FROM observation_previews WHERE target = ? AND attempt = ? AND id = ?",
        [target, attempt, id]);
      if (prior) { if (prior.sha !== sha) throw new Error("preview_replay_conflict"); return; }
      const run = await readRow(tx, target, attempt);
      if (run?.body_cleared_at != null) throw new Error("observation_expired");
      const usage = await queryOne<{ total: number }>(tx,
        "SELECT COALESCE(SUM(length(bytes)), 0) AS total FROM observation_previews WHERE target = ? AND attempt = ?", [target, attempt]);
      if (Number(usage?.total ?? 0) + bytes.length > 32 * 1024 * 1024) throw new Error("preview_run_limit");
      await tx.exec(`INSERT INTO observation_previews (target, attempt, id, sha, name, bytes, received_at)
        VALUES (?, ?, ?, ?, ?, ?, ?)`, [target, attempt, id, sha, png ? "preview.png" : "preview.jpg", bytes, now]);
    }, { mode: "write" });
  }

  async preview(target: string, attempt: string, id: string): Promise<{ name: string; bytes: Buffer } | null> {
    return queryOne<{ name: string; bytes: Buffer }>(this.db,
      "SELECT name, bytes FROM observation_previews WHERE target = ? AND attempt = ? AND id = ?", [target, attempt, id]);
  }

  /** フォーラムへ配達した。 画像の 7 日はここから数える (最初の配達の時刻を保つ)。 */
  async markPreviewDelivered(target: string, attempt: string, id: string, now: number): Promise<void> {
    await this.db.exec(
      "UPDATE observation_previews SET delivered_at = COALESCE(delivered_at, ?) WHERE target = ? AND attempt = ? AND id = ?",
      [now, target, attempt, id]);
  }
}
