/**
 * バグバウンティ企画 (bounty_events) の repository。 保存・照会・早期終了の CAS だけを持つ。
 * 検証と紐付けの判断は src/bounty/event-policy.ts が持つ (spec/feature/bug-bounty.md §0 §10 §18)。
 *
 * @implements SPEC-BOUNTY-EVENT
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";
import type { BountyEvent, BountyEventChannel, BountyEventFields } from "../bounty/event-policy.js";

interface BountyEventRow {
  id: string;
  title: string;
  starts_at: number;
  ends_at: number;
  projects_json: string;
  channels_json: string;
  guidance: string;
  /** 報奨の上書き (外した。 新しい行は NULL。 古い行の値は読まない)。 */
  reward_override_json: string | null;
  created_by: string;
  ended_early_at: number | null;
  ended_by: string | null;
  created_at: number;
  updated_at: number;
}

/** 企画と記録の項目 (作成者・時刻)。 */
export interface BountyEventRecord extends BountyEvent {
  createdBy: string;
  endedBy: string | null;
  createdAt: number;
  updatedAt: number;
}

export class BountyEventsRepo {
  constructor(private readonly db: DbQueryable) {}

  async create(fields: BountyEventFields, createdBy: string, now: number = Date.now()): Promise<BountyEventRecord> {
    const id = `be_${randomUUID().replace(/-/g, "")}`;
    await this.db.exec(`
      INSERT INTO bounty_events(id, title, starts_at, ends_at, projects_json, channels_json, guidance,
        reward_override_json, created_by, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [id, fields.title, fields.startsAt, fields.endsAt, JSON.stringify(fields.projects), JSON.stringify(fields.channels),
      fields.guidance, null, createdBy, now, now]);
    return (await this.find(id))!;
  }

  async find(id: string): Promise<BountyEventRecord | null> {
    const row = await queryOne<BountyEventRow>(this.db, "SELECT * FROM bounty_events WHERE id = ?", [id]);
    return row ? toRecord(row) : null;
  }

  /** 全件 (開始の新しい順)。 企画は少数なので段階の絞り込みは呼び出し側で行う。 */
  async list(): Promise<BountyEventRecord[]> {
    return (await this.db.query<BountyEventRow>("SELECT * FROM bounty_events ORDER BY starts_at DESC, id DESC"))
      .map(toRecord);
  }

  /** その時刻に開催中の企画。 */
  async listOpenAt(now: number): Promise<BountyEventRecord[]> {
    return (await this.db.query<BountyEventRow>(`
      SELECT * FROM bounty_events
      WHERE starts_at <= ? AND ends_at > ? AND (ended_early_at IS NULL OR ended_early_at > ?)
      ORDER BY ends_at, starts_at, id
    `, [now, now, now])).map(toRecord);
  }

  /** 編集。 検証済みの値をまとめて書く。 `expectUpdatedAt` が違えば (他の編集が先に入った) 書かず false。 */
  async update(id: string, fields: BountyEventFields, expectUpdatedAt: number, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE bounty_events SET title = ?, starts_at = ?, ends_at = ?, projects_json = ?, channels_json = ?, guidance = ?,
        reward_override_json = ?, updated_at = ?
      WHERE id = ? AND updated_at = ? AND ended_early_at IS NULL
    `, [fields.title, fields.startsAt, fields.endsAt, JSON.stringify(fields.projects), JSON.stringify(fields.channels),
      fields.guidance, null, now, id, expectUpdatedAt])).changes > 0;
  }

  /** 早期終了。 まだ早期終了しておらず、 終了時刻前のときだけ書く。 */
  async endEarly(id: string, endedBy: string, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE bounty_events SET ended_early_at = ?, ended_by = ?, updated_at = ?
      WHERE id = ? AND ended_early_at IS NULL AND ends_at > ?
    `, [now, endedBy, now, id, now])).changes > 0;
  }
}

function toRecord(row: BountyEventRow): BountyEventRecord {
  return {
    id: row.id,
    title: row.title,
    startsAt: row.starts_at,
    endsAt: row.ends_at,
    projects: parseList(row.projects_json),
    channels: parseList(row.channels_json) as BountyEventChannel[],
    guidance: row.guidance,
    endedEarlyAt: row.ended_early_at,
    createdBy: row.created_by,
    endedBy: row.ended_by,
    createdAt: row.created_at,
    updatedAt: row.updated_at,
  };
}

function parseList(raw: string): string[] {
  try {
    const parsed = JSON.parse(raw) as unknown;
    return Array.isArray(parsed) ? parsed.filter((item): item is string => typeof item === "string") : [];
  } catch {
    return [];
  }
}
