/**
 * `session_messages` — Discord egress と WebUI が共に読む「セッション作業ストリーム」
 * の正本 (spec/feature/session-message-layer.md §3.1)。
 *
 * `UNIQUE(session_id, dedupe_key)` で create/update を判定する。 projector が
 * 決定的に生成した dedupe_key が既にあれば同じ行を UPDATE (`edited_ts` を打つ)、
 * 無ければ新規行を INSERT する。 dedupe_key が null の呼び出しは常に INSERT
 * (SQLite は UNIQUE 制約で NULL 同士を別値として扱う)。
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";
import type {
  Attachment,
  Component,
  Embed,
  SessionMessageAuthorType,
} from "../shared/session-message-types.js";

export interface SessionMessageRow {
  id: number;
  session_id: string;
  ts: number;
  edited_ts: number | null;
  author_type: SessionMessageAuthorType;
  author_label: string;
  author_platform: string | null;
  content: string;
  embeds: Embed[] | null;
  components: Component[] | null;
  attachments: Attachment[] | null;
  reference_id: number | null;
  metadata: Record<string, unknown> | null;
  dedupe_key: string | null;
}

export interface UpsertSessionMessageInput {
  session_id: string;
  ts: number;
  author_type: SessionMessageAuthorType;
  author_label: string;
  author_platform?: string | null;
  content: string;
  embeds?: Embed[] | null;
  components?: Component[] | null;
  attachments?: Attachment[] | null;
  reference_id?: number | null;
  metadata?: Record<string, unknown> | null;
  dedupe_key?: string | null;
}

export interface UpsertSessionMessageResult {
  row: SessionMessageRow;
  op: "create" | "update";
}

interface RawRow {
  id: number;
  session_id: string;
  ts: number;
  edited_ts: number | null;
  author_type: string;
  author_label: string;
  author_platform: string | null;
  content: string;
  embeds: string | null;
  components: string | null;
  attachments: string | null;
  reference_id: number | null;
  metadata: string | null;
  dedupe_key: string | null;
}

export class SessionMessagesRepo {
  constructor(private readonly db: DbQueryable) {}

  async currentTurn(sessionId: string): Promise<SessionMessageRow | null> {
    const id = await this.findIdByDedupeKey(sessionId, "response-turn:current");
    return id === null ? null : this.getById(id);
  }

  /** dedupe_key の照合から書き込み・読み直しまでを 1 つの書き込みのトランザクションで行う。 */
  upsert(input: UpsertSessionMessageInput): Promise<UpsertSessionMessageResult> {
    return inWriteTransaction(this.db, (tx) => new SessionMessagesRepo(tx).upsertInTransaction(input));
  }

  private async upsertInTransaction(input: UpsertSessionMessageInput): Promise<UpsertSessionMessageResult> {
    const dedupeKey = input.dedupe_key ?? null;
    const existing = dedupeKey
      ? await queryOne<{ id: number }>(
          this.db,
          `SELECT id FROM session_messages WHERE session_id = ? AND dedupe_key = ?`,
          [input.session_id, dedupeKey],
        )
      : null;

    if (existing) {
      await this.db.exec(
          `UPDATE session_messages
             SET edited_ts = ?, author_type = ?, author_label = ?, author_platform = ?,
                 content = ?, embeds = ?, components = ?, attachments = ?,
                 reference_id = ?, metadata = ?
           WHERE id = ?`,
        [
          input.ts,
          input.author_type,
          input.author_label,
          input.author_platform ?? null,
          input.content,
          jsonOrNull(input.embeds),
          jsonOrNull(input.components),
          jsonOrNull(input.attachments),
          input.reference_id ?? null,
          jsonOrNull(input.metadata),
          existing.id,
        ],
      );
      return { row: (await this.getById(existing.id))!, op: "update" };
    }

    const inserted = await queryOne<{ id: number }>(
      this.db,
      `INSERT INTO session_messages(
         session_id, ts, author_type, author_label, author_platform,
         content, embeds, components, attachments, reference_id, metadata, dedupe_key
       ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
       RETURNING id`,
      [
        input.session_id,
        input.ts,
        input.author_type,
        input.author_label,
        input.author_platform ?? null,
        input.content,
        jsonOrNull(input.embeds),
        jsonOrNull(input.components),
        jsonOrNull(input.attachments),
        input.reference_id ?? null,
        jsonOrNull(input.metadata),
        dedupeKey,
      ],
    );
    return { row: (await this.getById(Number(inserted!.id)))!, op: "create" };
  }

  async getById(id: number): Promise<SessionMessageRow | null> {
    const row = await queryOne<RawRow>(this.db, `SELECT * FROM session_messages WHERE id = ?`, [id]);
    return row ? deserialize(row) : null;
  }

  async findIdByDedupeKey(session_id: string, dedupe_key: string): Promise<number | null> {
    const row = await queryOne<{ id: number }>(
      this.db, `SELECT id FROM session_messages WHERE session_id = ? AND dedupe_key = ?`, [session_id, dedupe_key],
    );
    return row?.id ?? null;
  }

  /**
   * Discord 互換ページング。 `before`/`after` はどちらも id カーソル (排他的)。
   * 両方省略時は最新 `limit` 件を時系列順で返す。 既定 50、 上限 200。
   */
  async list(
    session_id: string,
    opts: { before?: number; after?: number; limit?: number } = {},
  ): Promise<SessionMessageRow[]> {
    const limit = clampLimit(opts.limit);
    if (opts.after != null) {
      const rows = await this.db.query<RawRow>(
        `SELECT * FROM session_messages WHERE session_id = ? AND id > ? ORDER BY id ASC LIMIT ?`,
        [session_id, opts.after, limit],
      );
      return rows.map(deserialize);
    }
    if (opts.before != null) {
      const rows = await this.db.query<RawRow>(
        `SELECT * FROM session_messages WHERE session_id = ? AND id < ? ORDER BY id DESC LIMIT ?`,
        [session_id, opts.before, limit],
      );
      return rows.map(deserialize).reverse();
    }
    const rows = await this.db.query<RawRow>(
      `SELECT * FROM session_messages WHERE session_id = ? ORDER BY id DESC LIMIT ?`, [session_id, limit],
    );
    return rows.map(deserialize).reverse();
  }

  /** 未読件数の計算用: `id > since_id` の件数。 */
  async countAfter(session_id: string, since_id: number): Promise<number> {
    const row = await queryOne<{ n: number }>(
      this.db, `SELECT COUNT(*) AS n FROM session_messages WHERE session_id = ? AND id > ?`, [session_id, since_id],
    );
    return row?.n ?? 0;
  }

  async latest(session_id: string): Promise<SessionMessageRow | null> {
    const row = await queryOne<RawRow>(
      this.db, `SELECT * FROM session_messages WHERE session_id = ? ORDER BY id DESC LIMIT 1`, [session_id],
    );
    return row ? deserialize(row) : null;
  }

  /**
   * `ProjectContext` の起動時復元用: 直近 tool-use の dedupe_key を新しい順に返す。
   * 再起動でメモリ上の LRU が失われても、直後の tool-result frame が元の tool / Task
   * message を更新し、入力や結果本文を新しい行として再掲しないようにする。
   */
  async listRecentToolUseDedupeKeys(
    session_id: string,
    limit: number,
  ): Promise<Array<{ dedupe_key: string; metadata: Record<string, unknown> | null }>> {
    const rows = await this.db.query<{ dedupe_key: string; metadata: string | null }>(
      `SELECT dedupe_key, metadata FROM session_messages
        WHERE session_id = ? AND author_type IN ('tool', 'task') AND dedupe_key IS NOT NULL
        ORDER BY id DESC LIMIT ?`,
      [session_id, limit],
    );
    return rows.map((r) => ({
      dedupe_key: r.dedupe_key,
      metadata: parseRecordOrNull(r.metadata),
    }));
  }

  /** Storage 管理用: cutoff より古いメッセージを削除する。 */
  async purgeOlderThan(cutoffTs: number): Promise<number> {
    const { changes } = await this.db.exec(`DELETE FROM session_messages WHERE COALESCE(edited_ts, ts) < ?`, [cutoffTs]);
    return changes;
  }
}

function deserialize(row: RawRow): SessionMessageRow {
  return {
    id: row.id,
    session_id: row.session_id,
    ts: row.ts,
    edited_ts: row.edited_ts,
    author_type: row.author_type as SessionMessageAuthorType,
    author_label: row.author_label,
    author_platform: row.author_platform,
    content: row.content,
    embeds: parseArrayOrNull<Embed>(row.embeds),
    components: parseArrayOrNull<Component>(row.components),
    attachments: parseArrayOrNull<Attachment>(row.attachments),
    reference_id: row.reference_id,
    metadata: parseRecordOrNull(row.metadata),
    dedupe_key: row.dedupe_key,
  };
}

function jsonOrNull(value: unknown): string | null {
  return value == null ? null : JSON.stringify(value);
}

function safeParse(value: string | null): unknown {
  if (value == null) return null;
  try {
    return JSON.parse(value);
  } catch {
    return null;
  }
}

function parseArrayOrNull<T>(value: string | null): T[] | null {
  const parsed = safeParse(value);
  return Array.isArray(parsed) ? parsed as T[] : null;
}

function parseRecordOrNull(value: string | null): Record<string, unknown> | null {
  const parsed = safeParse(value);
  return parsed !== null && typeof parsed === "object" && !Array.isArray(parsed)
    ? parsed as Record<string, unknown>
    : null;
}

function clampLimit(n: number | undefined): number {
  if (typeof n !== "number" || !Number.isFinite(n) || n <= 0) return 50;
  return Math.min(Math.floor(n), 200);
}
