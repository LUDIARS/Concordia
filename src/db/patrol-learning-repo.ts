import { dialectOf } from "./port/dialect.js";
import { queryOne } from "./port/db-port.js";
/**
 * 巡回チャットの学習の永続 (spec/plan/2026-10-15-patrol-learning-design.md)。
 * - 断片: 発言 1 件 (msg:<chat id>) / 閉じた会話 1 件 (conv:<conversation id>) ごとに 1 行。 原文は持たない
 * - 学習 run: rule × 日で 1 回 (UNIQUE)
 */

import type { DbPort } from "./port/types.js";

export type FragmentKind = "message" | "conversation";

export interface LearningFragmentRow {
  id: number;
  rule_id: string;
  kind: FragmentKind;
  source_key: string;
  status: "ok" | "failed";
  /** JSON。 */
  signal: string | null;
  created_at: number;
  consumed_by: string | null;
}

export type LearningRunStatus = "applied" | "skipped" | "rejected" | "failed";

export interface LearningRunRow {
  run_id: string;
  rule_id: string;
  day: string;
  status: LearningRunStatus;
  fragment_count: number;
  proposal: string | null;
  applied: string | null;
  reason: string | null;
  revision: number | null;
  created_at: number;
}

/** 学習 run が使った会話 1 件 (発言: text = 発言本文 / 会話: text = 巡回の投稿、 replies = 返信)。 */
export interface LearningSourceRow {
  kind: FragmentKind;
  /** JSON (断片の要点: ジャンル・反応の人数など)。 */
  signal: string | null;
  created_at: number;
  text: string | null;
  /** 発言が返信だったときの返信先の本文。 */
  reply_to_text: string | null;
  replies: string[];
}

/** 断片を作る前の、 巡回会話へ受理された人間の返信。 */
export interface PendingReplyForFragment {
  inbound_chat_id: number;
  rule_id: string;
  text: string;
}

/** 断片を作る前の、 閉じた巡回会話。 */
export interface ClosedConversationForFragment {
  conversation_id: string;
  rule_id: string;
  root_chat_id: number;
  reply_count: number;
  unprompted_count: number;
  /** 会話の最初の投稿の素材の題 (トレンドの題)。 分からなければ null。 */
  material_title: string | null;
}

export class PatrolLearningRepo {
  constructor(private readonly db: DbPort) {}

  /** まだ断片にしていない返信 (since 以降に受理したもの)。 */
  async pendingReplies(sinceSec: number, limit: number): Promise<PendingReplyForFragment[]> {
    return await this.db.query<PendingReplyForFragment>(`SELECT ri.inbound_chat_id AS inbound_chat_id, rc.rule_id AS rule_id, cm.text AS text
         FROM rule_inbound ri
         JOIN rule_conversations rc ON rc.conversation_id = ri.conversation_id
         JOIN chat_messages cm ON cm.id = ri.inbound_chat_id
         LEFT JOIN patrol_learning_fragments f ON f.source_key = 'msg:' || ri.inbound_chat_id
        WHERE f.id IS NULL AND ri.received_at >= ?
        ORDER BY ri.inbound_chat_id
        LIMIT ?`, [sinceSec, limit]);
  }

  /**
   * まだ断片にしていない、 巡回の投稿先チャンネル (個別チャンネル) の返信でない人間の会話 (neco 2026-10-15「全部拾う」)。
   * 返信は rule_inbound 側 (pendingReplies) で扱う。
   */
  async pendingChannelMessages(sinceSec: number, limit: number): Promise<Array<{ chat_id: number; discord_channel_id: string; text: string }>> {
    const d = dialectOf(this.db);
    return await this.db.query<{ chat_id: number; discord_channel_id: string; text: string }>(`SELECT cm.id AS chat_id,
              ${d.jsonText("cm.metadata", "$.patrol_discord_channel_id")} AS discord_channel_id, cm.text AS text
         FROM chat_messages cm
         LEFT JOIN patrol_learning_fragments f ON f.source_key = 'msg:' || cm.id
        WHERE f.id IS NULL AND cm.ts >= ? AND cm.in_reply_to IS NULL
          AND ${d.jsonValid("cm.metadata")}
          AND ${d.jsonText("cm.metadata", "$.source")} = 'discord'
          AND COALESCE(${d.jsonText("cm.metadata", "$.discord_user_id")}, '') <> ''
          AND COALESCE(${d.jsonText("cm.metadata", "$.patrol_discord_channel_id")}, '') <> ''
        ORDER BY cm.id
        LIMIT ?`, [sinceSec, limit]);
  }

  /** まだ断片にしていない、 閉じた会話 (since 以降に作られたもの)。 */
  async closedConversations(sinceSec: number, limit: number): Promise<ClosedConversationForFragment[]> {
    return await this.db.query<ClosedConversationForFragment>(`SELECT rc.conversation_id, rc.rule_id, rc.root_chat_id, rc.reply_count, rc.unprompted_count,
              (SELECT ${dialectOf(this.db).jsonText("rr.material_snapshot", "$.title")} FROM rule_runs rr
                WHERE rr.chat_message_id = rc.root_chat_id AND rr.material_snapshot IS NOT NULL
                  AND ${dialectOf(this.db).jsonValid("rr.material_snapshot")}
                LIMIT 1) AS material_title
         FROM rule_conversations rc
         LEFT JOIN patrol_learning_fragments f ON f.source_key = 'conv:' || rc.conversation_id
        WHERE f.id IS NULL AND rc.status <> 'open' AND rc.created_at >= ?
        ORDER BY rc.created_at
        LIMIT ?`, [sinceSec, limit]);
  }

  /** 直近の発言の断片に出た話題のキーワード (直近の話題の減点に使う)。 */
  async recentKeywords(ruleId: string, sinceSec: number): Promise<Array<{ keyword: string; created_at: number }>> {
    const rows = await this.db.query<{ signal: string | null; created_at: number }>(`SELECT signal, created_at FROM patrol_learning_fragments
        WHERE rule_id = ? AND kind = 'message' AND status = 'ok' AND created_at >= ?
        ORDER BY created_at DESC LIMIT 200`, [ruleId, sinceSec]);
    const out: Array<{ keyword: string; created_at: number }> = [];
    for (const r of rows) {
      try {
        const keywords = (JSON.parse(r.signal ?? "{}") as { keywords?: unknown }).keywords;
        if (Array.isArray(keywords)) for (const k of keywords) if (typeof k === "string" && k) out.push({ keyword: k, created_at: r.created_at });
      } catch {
        // 読めない断片は使わない
      }
    }
    return out;
  }

  async countMessageFragmentsSince(ruleId: string, sinceSec: number): Promise<number> {
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM patrol_learning_fragments WHERE rule_id = ? AND kind = 'message' AND created_at >= ?`, [ruleId, sinceSec]);
    return row?.n ?? 0;
  }

  /** 同じ発言・会話は 1 度だけ (source_key UNIQUE)。 入れられたら true。 */
  async insertFragment(input: { rule_id: string; kind: FragmentKind; source_key: string; status: "ok" | "failed"; signal: unknown; now: number }): Promise<boolean> {
    const r = await this.db.exec(`INSERT INTO patrol_learning_fragments(rule_id, kind, source_key, status, signal, created_at)
       VALUES (?, ?, ?, ?, ?, ?) ON CONFLICT(source_key) DO NOTHING`, [input.rule_id, input.kind, input.source_key, input.status, input.signal === null ? null : JSON.stringify(input.signal), input.now]);
    return Number(r.changes ?? 0) > 0;
  }

  /** 学習にまだ使っていない、 読めた断片。 */
  async unconsumed(ruleId: string, limit = 200): Promise<LearningFragmentRow[]> {
    return await this.db.query<LearningFragmentRow>(`SELECT * FROM patrol_learning_fragments
        WHERE rule_id = ? AND consumed_by IS NULL AND status = 'ok'
        ORDER BY created_at LIMIT ?`, [ruleId, limit]);
  }

  async consume(ids: readonly number[], runId: string): Promise<void> {
    await this.db.transaction(async (tx) => {
      for (const id of ids) await tx.exec(`UPDATE patrol_learning_fragments SET consumed_by = ? WHERE id = ? AND consumed_by IS NULL`, [runId, id]);
    }, { mode: "write" });
  }

  async hasRun(ruleId: string, day: string): Promise<boolean> {
    return !!(await queryOne(this.db, `SELECT 1 FROM patrol_learning_runs WHERE rule_id = ? AND day = ?`, [ruleId, day]));
  }

  /** rule × 日で 1 回だけ記録できる。 既にあれば false。 */
  async recordRun(row: Omit<LearningRunRow, "created_at"> & { now: number }): Promise<boolean> {
    const r = await this.db.exec(`INSERT INTO patrol_learning_runs(run_id, rule_id, day, status, fragment_count, proposal, applied, reason, revision, created_at)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(rule_id, day) DO NOTHING`, [row.run_id, row.rule_id, row.day, row.status, row.fragment_count, row.proposal, row.applied, row.reason, row.revision, row.now]);
    return Number(r.changes ?? 0) > 0;
  }

  async listRuns(ruleId: string, limit = 30): Promise<LearningRunRow[]> {
    return await this.db.query<LearningRunRow>(`SELECT * FROM patrol_learning_runs WHERE rule_id = ? ORDER BY created_at DESC LIMIT ?`, [ruleId, Math.min(Math.max(1, limit), 100)]);
  }

  /** 学習 run のある直近の日 (新しい順)。 */
  async recentLearningDays(limit: number): Promise<string[]> {
    return (await this.db.query<{ day: string }>(`SELECT DISTINCT day FROM patrol_learning_runs ORDER BY day DESC LIMIT ?`, [Math.min(Math.max(1, limit), 60)])).map((r) => r.day);
  }

  /** その日の全 rule の学習 run (Memoria の日記へ載せる)。 */
  async listRunsByDay(day: string): Promise<LearningRunRow[]> {
    return await this.db.query<LearningRunRow>(`SELECT * FROM patrol_learning_runs WHERE day = ? ORDER BY rule_id ASC`, [day]);
  }

  /**
   * 学習 run が使った会話 (断片の元の発言)。 断片は原文を持たないので、 表示のときだけ会話記録から引く。
   * 発言者の名前は返さない。 消えた発言は text = null。
   */
  async sourcesForRun(runId: string): Promise<LearningSourceRow[]> {
    const fragments = await this.db.query<{ kind: FragmentKind; source_key: string; signal: string | null; created_at: number }>(`SELECT kind, source_key, signal, created_at FROM patrol_learning_fragments
        WHERE consumed_by = ? ORDER BY created_at, id`, [runId]);
    const out: LearningSourceRow[] = [];
    for (const f of fragments) out.push(await this.sourceOf(f));
    return out;
  }

  private async sourceOf(
    f: { kind: FragmentKind; source_key: string; signal: string | null; created_at: number },
  ): Promise<LearningSourceRow> {
    {
      const base = { kind: f.kind, signal: f.signal, created_at: f.created_at };
      if (f.kind === "message") {
        const row = await queryOne<{ text: string; reply_to_text: string | null }>(this.db, `SELECT cm.text AS text, parent.text AS reply_to_text
         FROM chat_messages cm LEFT JOIN chat_messages parent ON parent.id = cm.in_reply_to
        WHERE cm.id = ?`, [Number(f.source_key.slice("msg:".length))]);
        return { ...base, text: row?.text ?? null, reply_to_text: row?.reply_to_text ?? null, replies: [] };
      }
      const conversationId = f.source_key.slice("conv:".length);
      const post = await queryOne<{ text: string }>(this.db, `SELECT cm.text AS text FROM rule_conversations rc JOIN chat_messages cm ON cm.id = rc.root_chat_id
        WHERE rc.conversation_id = ?`, [conversationId]);
      const rows = await this.db.query<{ text: string }>(`SELECT cm.text AS text FROM rule_inbound ri JOIN chat_messages cm ON cm.id = ri.inbound_chat_id
        WHERE ri.conversation_id = ? ORDER BY ri.inbound_chat_id LIMIT 10`, [conversationId]);
      return { ...base, text: post?.text ?? null, reply_to_text: null, replies: rows.map((r) => r.text) };
    }
  }

  async recentFragments(ruleId: string, limit = 50): Promise<LearningFragmentRow[]> {
    return await this.db.query<LearningFragmentRow>(`SELECT * FROM patrol_learning_fragments WHERE rule_id = ? ORDER BY created_at DESC LIMIT ?`, [ruleId, Math.min(Math.max(1, limit), 200)]);
  }
}
