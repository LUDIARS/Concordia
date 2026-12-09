// Discord-UI 統合用の SQLite repo (spec/discord-ui.md)。
// 4 table: discord_config / discord_session_channels / discord_message_map /
// chat_message_reactions の最小 CRUD を提供する.

import { queryOne } from "./port/db-port.js";
import { inWriteTransaction } from "./port/write-transaction.js";
import type { DbQueryable } from "./port/types.js";
import { kvConfigTable, type KvConfigOps } from "./kv-config-table.js";

const nowSec = (): number => Math.floor(Date.now() / 1000);

// ─── discord_config (key/value) ─────────────────────────────────────────

/** トランザクションの中で使う discord_config の口 (scope の前置きは済ませてある)。 読み取りは DB を読む。 */
export interface DiscordConfigOps {
  get(key: string): Promise<string | null>;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
}

/**
 * 読み取り (`get`・`all`) は表の写しから同期で返す (src/db/kv-config-table.ts)。 別のプロセスの書き込みは
 * 定期の読み直し (5 秒) の後に見える。 書き込みと比較して書く (`compareAndSwap`) は DB で行う。
 */
export interface DiscordConfigRepo {
  get(key: string): string | null;
  /** 写しではなく DB を読む。 */
  read(key: string): Promise<string | null>;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
  all(): Record<string, string>;
  /** 呼ぶ側が開いたトランザクションの中で書く口。 */
  on(tx: DbQueryable): DiscordConfigOps;
  /** 複数のキーの書き込み・読んで書き戻す更新を 1 つの書き込みのトランザクションで行う。 run の中では ops だけを使う。 */
  transaction<T>(run: (ops: DiscordConfigOps) => Promise<T>): Promise<T>;
  /** 写しを読み終えたら resolve する。 */
  readonly ready: Promise<void>;
}

/**
 * discord_config を key/value で読み書きする。
 *
 * `scope` は子会社 Bot 用の namespacing。 既定 '' (本社) は従来どおりキー無加工で、
 * 既存 DB と完全互換。 子会社は `sub:<id>` を渡すと全キーに `<scope>::` を前置し、
 * 別 guild のレイアウト (category id 等) が本社と混ざらないようにする。 all() は
 * その scope のキーのみを prefix 除去して返す (ingress の resolveMetaKind 等が
 * scope 内で閉じる)。
 */
export function makeDiscordConfigRepo(db: DbQueryable, scope = ""): DiscordConfigRepo {
  const table = kvConfigTable(db, "discord_config");
  const prefix = scope ? `${scope}::` : "";
  const k = (key: string): string => `${prefix}${key}`;
  const scoped = (ops: KvConfigOps): DiscordConfigOps => ({
    get: (key) => ops.get(k(key)),
    set: (key, value) => ops.set(k(key), value),
    delete: (key) => ops.delete(k(key)),
    compareAndSwap: (key, expected, value) => ops.compareAndSwap(k(key), expected, value),
  });
  return {
    ready: table.ready,
    get(key) {
      return table.peek(k(key));
    },
    read(key) {
      return table.read(k(key));
    },
    set(key, value) {
      return table.set(k(key), value);
    },
    delete(key) {
      return table.delete(k(key));
    },
    compareAndSwap(key, expected, value) {
      return table.compareAndSwap(k(key), expected, value);
    },
    on(tx) {
      return scoped(table.on(tx));
    },
    transaction(run) {
      return table.transaction((ops) => run(scoped(ops)));
    },
    all() {
      const out: Record<string, string> = {};
      for (const [key, value] of table.peekAll()) {
        if (prefix) {
          if (!key.startsWith(prefix)) continue;
          out[key.slice(prefix.length)] = value;
        } else {
          // 本社 scope ('') は子会社キー (sub:...::) を除外する。
          if (key.includes("::")) continue;
          out[key] = value;
        }
      }
      return out;
    },
  };
}

// ─── discord_session_channels ────────────────────────────────────────────

export type DiscordSessionStatus = "active" | "lost" | "ended";
export type DiscordChannelKind = "channel" | "thread";

/**
 * チャンネル名先頭絵文字の「表示状態」。
 * status とは別軸: active 中でも working (⚙️) ⟷ active (🟢) を切り替える。
 * チャンネル名文字列から推定せず、このカラムを権威データとする (three-out redesign)。
 */
export type ChannelDisplayState = "working" | "active" | "lost" | "ended";

export interface DiscordSessionChannelRow {
  session_id: string;
  channel_id: string;
  channel_kind: DiscordChannelKind;
  webhook_id: string | null;
  webhook_token: string | null;
  status: DiscordSessionStatus;
  display_state: ChannelDisplayState;
  agent_type: string | null;
  name_body: string | null;
  delegation_emoji: string | null;
  surface_message_id: string | null;
  last_rename_ts: number;
  scope: string;
  /** 1 = /ch_name で名前を固定 (title_renamed による name_body 上書きを抑止)。 */
  name_locked: number;
  ts: number;
}

export interface DiscordSessionChannelsRepo {
  findBySessionId(sessionId: string): Promise<DiscordSessionChannelRow | null>;
  findByChannelId(channelId: string): Promise<DiscordSessionChannelRow | null>;
  /** 束縛のあるチャンネル・スレッドの ID (scope 横断。 受信の振り分けの写しに使う)。 */
  listChannelIds(): Promise<string[]>;
  upsert(input: {
    session_id: string;
    channel_id: string;
    channel_kind?: DiscordChannelKind;
    webhook_id?: string | null;
    webhook_token?: string | null;
    status?: DiscordSessionStatus;
    display_state?: ChannelDisplayState;
    agent_type?: string | null;
    name_body?: string | null;
    delegation_emoji?: string | null;
    surface_message_id?: string | null;
  }): Promise<void>;
  setWebhook(sessionId: string, webhookId: string, webhookToken: string): Promise<void>;
  /** session 行の webhook_id / webhook_token を NULL に戻す (webhook 削除時)。 */
  clearWebhook(sessionId: string): Promise<void>;
  setStatus(sessionId: string, status: DiscordSessionStatus): Promise<void>;
  /**
   * /ch_name 用。 name_body を固定値に更新し name_locked=1 を立てる。
   * 以後 setDisplayState(nameBody) / title 由来の name_body 上書きを抑止する。
   */
  setNameLock(sessionId: string, nameBody: string): Promise<void>;
  /** display_state / agent_type / name_body をまとめて更新する。 */
  setDisplayState(
    sessionId: string,
    displayState: ChannelDisplayState,
    agentType?: string | null,
    nameBody?: string | null,
  ): Promise<void>;
  /**
   * channel rename 直前に呼び、 5 分以内に rename 済なら false を返す
   * (rate limit guard)。 真を返したら ts も更新する。
   */
  tryClaimRename(sessionId: string, cooldownSec: number, now?: number): Promise<boolean>;
  listActive(): Promise<DiscordSessionChannelRow[]>;
  listAll(): Promise<DiscordSessionChannelRow[]>;
  /**
   * scope 内で、 束縛行の status は X でないのに sessions 側は既に X になっている session_id を返す。
   * lost / ended の照合が行ごとに sessions.metadata を読み直していた (本社で 1 回 1.9 秒の停止) のを、
   * 1 回の JOIN で済ませるため (spec/plan/2026-11-21-cc-full-scan-elimination.md FS-16)。
   * sessions 行が無い束縛は返さない (行ごとの判定でも偽だった。 それは findOrphanedSessionChannels の担当)。
   */
  listSessionStatusDrift(status: "lost" | "ended"): Promise<string[]>;
  /** sessions 行を失った active channel を scope 内で返す。 */
  findOrphanedSessionChannels(): Promise<DiscordSessionChannelRow[]>;
  deleteBySessionId(sessionId: string): Promise<void>;
}

/**
 * `scope` は子会社 Bot 用の per-guild namespacing。 '' = 本社。 listActive/listAll は
 * scope で絞り、 upsert は行に scope を刻む。 find 系/delete 系は session_id/channel_id が
 * 全 scope 横断で一意なため scope 非依存 (1 セッションは 1 scope にしか属さない)。
 */
export function makeDiscordSessionChannelsRepo(db: DbQueryable, scope = ""): DiscordSessionChannelsRepo {
  return {
    async findBySessionId(sessionId) {
      return (
        (await queryOne<DiscordSessionChannelRow>(db, "SELECT * FROM discord_session_channels WHERE session_id = ?", [sessionId])) ?? null
      );
    },
    async listChannelIds() {
      return (await db.query<{ channel_id: string }>("SELECT DISTINCT channel_id FROM discord_session_channels")).map((row) => row.channel_id);
    },
    async findByChannelId(channelId) {
      // channel_id は歴史的に UNIQUE でなく、 チャンネル再利用で同一 channel_id の行が
      // 複数残りうる。 旧実装 (無 ORDER BY の .get) は任意の 1 行を返し、 受信メッセージが
      // 別セッションへ inject される混入の温床だった。 「最新の active 束縛が勝つ」 を
      // 決定論として固定する。
      return (
        (await queryOne<DiscordSessionChannelRow>(db, `SELECT * FROM discord_session_channels WHERE channel_id = ?
             ORDER BY (status = 'active') DESC, ts DESC, rowid DESC LIMIT 1`, [channelId])) ?? null
      );
    },
    async upsert(input) {
      await db.exec(`INSERT INTO discord_session_channels
           (session_id, channel_id, channel_kind, webhook_id, webhook_token, status,
             display_state, agent_type, name_body, delegation_emoji, surface_message_id, last_rename_ts, scope, ts)
          VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 0, ?, ?)
         ON CONFLICT(session_id) DO UPDATE SET
           webhook_id       = COALESCE(excluded.webhook_id,       discord_session_channels.webhook_id),
           webhook_token    = COALESCE(excluded.webhook_token,    discord_session_channels.webhook_token),
           status           = excluded.status,
           display_state    = excluded.display_state,
           agent_type       = COALESCE(excluded.agent_type,       discord_session_channels.agent_type),
           name_body        = COALESCE(excluded.name_body,        discord_session_channels.name_body),
           delegation_emoji = COALESCE(excluded.delegation_emoji, discord_session_channels.delegation_emoji),
           surface_message_id = COALESCE(excluded.surface_message_id, discord_session_channels.surface_message_id),
           ts               = excluded.ts`, [input.session_id,
        input.channel_id,
        input.channel_kind ?? "channel",
        input.webhook_id ?? null,
        input.webhook_token ?? null,
        input.status ?? "active",
        input.display_state ?? "active",
        input.agent_type ?? null,
        input.name_body ?? null,
        input.delegation_emoji ?? null,
        input.surface_message_id ?? null,
        scope,
        nowSec()]);
    },
    async setWebhook(sessionId, webhookId, webhookToken) {
      await db.exec(`UPDATE discord_session_channels SET webhook_id = ?, webhook_token = ? WHERE session_id = ?`, [webhookId, webhookToken, sessionId]);
    },
    async clearWebhook(sessionId) {
      await db.exec(`UPDATE discord_session_channels SET webhook_id = NULL, webhook_token = NULL WHERE session_id = ?`, [sessionId]);
    },
    async setStatus(sessionId, status) {
      await db.exec(`UPDATE discord_session_channels SET status = ? WHERE session_id = ?`, [status, sessionId]);
    },
    async setNameLock(sessionId, nameBody) {
      await db.exec(`UPDATE discord_session_channels SET name_body = ?, name_locked = 1 WHERE session_id = ?`, [nameBody, sessionId]);
    },
    async setDisplayState(sessionId, displayState, agentType, nameBody) {
      if (agentType !== undefined && nameBody !== undefined) {
        await db.exec(`UPDATE discord_session_channels
           SET display_state = ?, agent_type = ?, name_body = ?
           WHERE session_id = ?`, [displayState, agentType ?? null, nameBody ?? null, sessionId]);
      } else if (agentType !== undefined) {
        await db.exec(`UPDATE discord_session_channels SET display_state = ?, agent_type = ? WHERE session_id = ?`, [displayState, agentType ?? null, sessionId]);
      } else if (nameBody !== undefined) {
        await db.exec(`UPDATE discord_session_channels SET display_state = ?, name_body = ? WHERE session_id = ?`, [displayState, nameBody ?? null, sessionId]);
      } else {
        await db.exec(`UPDATE discord_session_channels SET display_state = ? WHERE session_id = ?`, [displayState, sessionId]);
      }
    },
    async tryClaimRename(sessionId, cooldownSec, now = nowSec()) {
      // 読んでから書くと並んだ二つが両方通るので、条件付きの UPDATE 一つで取り合う。
      const result = await db.exec(
        `UPDATE discord_session_channels SET last_rename_ts = ?
          WHERE session_id = ? AND ? - last_rename_ts >= ?`,
        [now, sessionId, now, cooldownSec],
      );
      return result.changes > 0;
    },
    async listActive() {
      return await db.query<DiscordSessionChannelRow>("SELECT * FROM discord_session_channels WHERE status = 'active' AND scope = ?", [scope]);
    },
    async listAll() {
      return await db.query<DiscordSessionChannelRow>("SELECT * FROM discord_session_channels WHERE scope = ?", [scope]);
    },
    async listSessionStatusDrift(status) {
      const rows = await db.query<{ session_id: string }>(`SELECT c.session_id AS session_id
             FROM discord_session_channels c
             JOIN sessions s ON s.id = c.session_id
            WHERE c.scope = ? AND c.status <> ? AND s.status = ?`, [scope, status, status]);
      return rows.map((row) => row.session_id);
    },
    async findOrphanedSessionChannels() {
      return await db.query<DiscordSessionChannelRow>(`SELECT * FROM discord_session_channels
           WHERE status = 'active' AND session_id NOT IN (SELECT id FROM sessions) AND scope = ?`, [scope]);
    },
    async deleteBySessionId(sessionId) {
      await db.exec("DELETE FROM discord_session_channels WHERE session_id = ?", [sessionId]);
    },
  };
}

/**
 * sessions の終了・削除と同じ transaction で Discord 側の束縛を閉じる。
 * Discord API の archive は次回 reconcile が行うため、DB の整合性だけをここで保証する。
 */
function endDiscordSessionChannelsSql(count: number): string {
  const placeholders = Array.from({ length: count }, () => "?").join(",");
  return `UPDATE discord_session_channels
        SET status = 'ended', display_state = 'ended'
      WHERE session_id IN (${placeholders})
        AND (status <> 'ended' OR display_state <> 'ended')`;
}

/** セッションの掃除のトランザクションの中で Discord の束縛を閉じる (spec/design/db-port.md)。 */
export async function endDiscordSessionChannelsOn(db: DbQueryable, sessionIds: readonly string[]): Promise<void> {
  if (sessionIds.length === 0) return;
  await db.exec(endDiscordSessionChannelsSql(sessionIds.length), sessionIds);
}

// ─── discord_message_map (Discord message_id → chat_messages.id) ─────────

export interface DiscordMessageMapRepo {
  /** Discord に投稿成功後に呼ぶ. 既知の chat_messages.id を紐付ける. */
  put(discordMessageId: string, chatMessageId: number): Promise<void>;
  /** Reaction 受信時に chat_messages.id を逆引きする. */
  findChatId(discordMessageId: string): Promise<number | null>;
  /** chat_messages.id から Discord に届いた message_id を引く (配達の照合用)。 未送信 / 不明は null。 */
  findDiscordId(chatMessageId: number): Promise<string | null>;
}

export function makeDiscordMessageMapRepo(db: DbQueryable): DiscordMessageMapRepo {
  return {
    async put(discordMessageId, chatMessageId) {
      await db.exec(`INSERT INTO discord_message_map (discord_message_id, chat_message_id, ts) VALUES (?, ?, ?)
         ON CONFLICT(discord_message_id) DO UPDATE SET chat_message_id = excluded.chat_message_id`, [discordMessageId, chatMessageId, nowSec()]);
    },
    async findChatId(discordMessageId) {
      const row = await queryOne<{ chat_message_id: number }>(db, "SELECT chat_message_id FROM discord_message_map WHERE discord_message_id = ?", [discordMessageId]);
      return row?.chat_message_id ?? null;
    },
    async findDiscordId(chatMessageId) {
      const row = await queryOne<{ discord_message_id: string }>(db, "SELECT discord_message_id FROM discord_message_map WHERE chat_message_id = ? ORDER BY ts DESC LIMIT 1", [chatMessageId]);
      return row?.discord_message_id ?? null;
    },
  };
}

// ─── chat_message_reactions ──────────────────────────────────────────────

export type ReactionKind = "fine" | "bad" | `raw:${string}`;

/**
 * Discord emoji を Concordia の reaction kind に正規化する.
 *  - 👍 / ✅ / ❤️ (各種 hearts) → 'fine'
 *  - 👎 / ❌  → 'bad'
 *  - その他   → 'raw:<emoji>'
 */
export function classifyEmoji(emoji: string): ReactionKind {
  const fine = new Set(["👍", "✅", "❤️", "♥️", "💖", "🩷", "❤", "🟢"]);
  const bad = new Set(["👎", "❌", "🟥", "💢"]);
  if (fine.has(emoji)) return "fine";
  if (bad.has(emoji)) return "bad";
  return `raw:${emoji}`;
}

export interface ChatMessageReactionsRepo {
  add(input: { message_id: number; discord_user_id: string; kind: ReactionKind }): Promise<void>;
  remove(input: { message_id: number; discord_user_id: string; kind: ReactionKind }): Promise<void>;
  countByMessage(messageId: number): Promise<{ fine: number; bad: number; other: number }>;
  /**
   * 反応したユーザー数 (kind ごとではなく人数)。 同じ人の複数絵文字で閾値を越えないよう、
   * 巡回チャットの追投稿判定はこちらを使う (spec/feature/patrol-chat.md §7)。 remove 済みは数えない。
   */
  reactorsByMessage(messageId: number): Promise<{ distinct: number; fine: number; bad: number }>;
}

export function makeChatMessageReactionsRepo(db: DbQueryable): ChatMessageReactionsRepo {
  return {
    async add(input) {
      await db.exec(`INSERT INTO chat_message_reactions (message_id, discord_user_id, kind, ts)
         VALUES (?, ?, ?, ?)
         ON CONFLICT(message_id, discord_user_id, kind) DO NOTHING`, [input.message_id, input.discord_user_id, input.kind, nowSec()]);
    },
    async remove(input) {
      await db.exec(`DELETE FROM chat_message_reactions
         WHERE message_id = ? AND discord_user_id = ? AND kind = ?`, [input.message_id, input.discord_user_id, input.kind]);
    },
    async countByMessage(messageId) {
      const rows = await db.query<{ kind: string; n: number }>(`SELECT kind, COUNT(*) as n FROM chat_message_reactions
           WHERE message_id = ? GROUP BY kind`, [messageId]);
      let fine = 0;
      let bad = 0;
      let other = 0;
      for (const r of rows) {
        if (r.kind === "fine") fine = r.n;
        else if (r.kind === "bad") bad = r.n;
        else other += r.n;
      }
      return { fine, bad, other };
    },
    async reactorsByMessage(messageId) {
      const row = await queryOne<{ distinct_users: number; fine_users: number; bad_users: number }>(db, `SELECT
             COUNT(DISTINCT discord_user_id) AS distinct_users,
             COUNT(DISTINCT CASE WHEN kind = 'fine' THEN discord_user_id END) AS fine_users,
             COUNT(DISTINCT CASE WHEN kind = 'bad' THEN discord_user_id END) AS bad_users
           FROM chat_message_reactions WHERE message_id = ?`, [messageId]);
      return { distinct: row?.distinct_users ?? 0, fine: row?.fine_users ?? 0, bad: row?.bad_users ?? 0 };
    },
  };
}

export interface DiscordPendingQuestionRow {
  kind?: "question" | "plan_approval";
  provider_request_id?: string | null;
  /** Closed without a human answer. Missing only in older adapter fixtures. */
  closed_at?: number | null;
  close_after?: number | null;
  close_reason?: string | null;
  id: number;
  session_id: string;
  question: string;
  options_json: string;
  discord_message_id: string | null;
  /** カードを実際に投稿したチャンネル。 親面フォールバック時は子の面と異なる。 */
  discord_channel_id: string | null;
  answered_at: number | null;
  answer_index: number | null;
  answer_text: string | null;
  multi_select: number;
  answer_indices_json: string | null;
  /**
   * 委託子の質問を一次受けした親 (委託元) セッション。 非 null = **人間へはまだ
   * 配信していない**。 委託の質問は親が裁き、 親が裁けないときだけ人間へ上げる。
   */
  parent_session_id: string | null;
  /** 人間へ上げた時刻 (明示エスカレーション / タイムアウト自動エスカレーション)。 */
  escalated_at: number | null;
  ts: number;
}

/**
 * Pending question の option entry.
 *   - 旧形式: `string` (label のみ)
 *   - 新形式: `{ label, description? }` (Claude AskUserQuestion の option schema)
 * 内部では常に `{ label, description? }` に正規化して保存する.
 */
export interface PendingQuestionOption {
  label: string;
  description?: string;
}

export interface DiscordPendingQuestionsRepo {
  findByProviderRequest(sessionId: string, requestId: string): Promise<DiscordPendingQuestionRow | null>;
  insert(input: {
    kind?: "question" | "plan_approval";
    providerRequestId?: string | null;
    session_id: string;
    question: string;
    human_action?: string;
    options: Array<PendingQuestionOption | string>;
    multiSelect?: boolean;
    /** 委託子の質問なら親 (委託元) の session id。 人間へは配信しない印。 */
    parentSessionId?: string | null;
  }): Promise<DiscordPendingQuestionRow>;
  /**
   * 親が裁けない質問を人間へ上げる。 二重配信を防ぐため、 未回答かつ未
   * エスカレーションの行だけを更新して true を返す。
   */
  markEscalated(id: number): Promise<boolean>;
  /**
   * 親へ一次配信したまま `olderThanTs` より前から放置されている質問を返す
   * (未回答 / 未エスカレーション)。 タイムアウト自動エスカレーションが引く。
   */
  listStaleParentRelayed(olderThanTs: number, limit: number): Promise<DiscordPendingQuestionRow[]>;
  setDiscordMessageId(id: number, discordMessageId: string, discordChannelId?: string): Promise<void>;
  appendQuestionNotice(id: number, notice: string): Promise<DiscordPendingQuestionRow | null>;
  markAnswered(id: number, answerIndex: number, answerText: string): Promise<void>;
  /** 複数選択回答。answer_index には先頭 index、answer_indices_json に全 index を記録。 */
  markAnsweredMulti(id: number, answerIndices: number[], answerText: string): Promise<void>;
  /** 自由文 (Other) 回答。answer_index は null、answer_text に本文。 */
  markAnsweredOther(id: number, answerText: string): Promise<void>;
  /**
   * picker がローカル（端末キーボード）で回答され、リモート回答なしに解決した場合に
   * 呼ぶ。answered_at を立てて以後の answer-question / ボタン押下を弾く（stray 注入防止）。
   * answer_index は null（リモート選択ではないため）。
   */
  markResolvedLocally(id: number): Promise<void>;
  findById(id: number): Promise<DiscordPendingQuestionRow | null>;
  findLatestUnanswered(sessionId: string): Promise<DiscordPendingQuestionRow | null>;
  /**
   * そのセッションの未回答質問を古い順に返す。 人間が戻ってきたときの通知
   * (spec/feature/approval-inbox.md §3.2) が全件を一覧にするために使う。
   */
  listUnanswered(sessionId: string): Promise<DiscordPendingQuestionRow[]>;
  /**
   * 同一 session で同じ question 文の **未回答** 行があれば返す (冪等化用)。
   * AskUserQuestion は picker-open 時 (PreToolUse hook) と transcript-tail
   * (回答後) の 2 経路から POST され得るので、 2 度目を重複投稿させないために使う。
   */
  findUnansweredByQuestion(sessionId: string, question: string): Promise<DiscordPendingQuestionRow | null>;
  /**
   * 同一 session で同じ question 文の **最近回答済** 行があれば返す (冪等化用)。
   * picker-open での早期投稿 → 回答 → その後に transcript-tail が遅れて同じ
   * question を再 POST してくるケースで、 未回答行が無いため
   * findUnansweredByQuestion では弾けない。 回答済でも sinceTs 以降の行を拾えば
   * 「回答後に重複カードが生える」事故を防げる。
   */
  findRecentlyAnsweredByQuestion(
    sessionId: string,
    question: string,
    sinceTs: number,
  ): Promise<DiscordPendingQuestionRow | null>;
  /**
   * 回答済み設問を新しい順に返す (フェーズ文脈索引 — phase-compaction §2 参照層)。
   * 契約カードも同じ pending question 基盤に載るため、契約回答もここに含まれる。
   */
  listAnsweredBySession(sessionId: string, limit?: number): Promise<DiscordPendingQuestionRow[]>;
}

/** options_json を `PendingQuestionOption[]` にパースする (旧形式 string[] も対応). */
export function parsePendingQuestionOptions(optionsJson: string): PendingQuestionOption[] {
  let raw: unknown;
  try {
    raw = JSON.parse(optionsJson);
  } catch {
    return [];
  }
  if (!Array.isArray(raw)) return [];
  const out: PendingQuestionOption[] = [];
  for (const opt of raw) {
    if (typeof opt === "string") {
      if (opt.trim()) out.push({ label: opt.trim() });
      continue;
    }
    if (opt && typeof opt === "object") {
      const label = (opt as { label?: unknown }).label;
      const description = (opt as { description?: unknown }).description;
      if (typeof label === "string" && label.trim()) {
        const normalized: PendingQuestionOption = { label: label.trim() };
        if (typeof description === "string" && description.trim()) {
          normalized.description = description.trim();
        }
        out.push(normalized);
      }
    }
  }
  return out;
}

export function makeDiscordPendingQuestionsRepo(db: DbQueryable): DiscordPendingQuestionsRepo {
  return {
    async findByProviderRequest(sessionId, requestId) {
      return await queryOne<DiscordPendingQuestionRow>(db, "SELECT * FROM discord_pending_questions WHERE session_id = ? AND provider_request_id = ?", [sessionId, requestId]) ?? null;
    },
    async insert(input) {
      const ts = nowSec();
      // 旧形式 string も新形式 {label, description?} も受け入れ、 保存時に正規化する.
      const normalized: PendingQuestionOption[] = input.options
        .map((o) => (typeof o === "string" ? ({ label: o } as PendingQuestionOption) : o))
        .filter((o) => typeof o.label === "string" && o.label.trim().length > 0);
      const row = await queryOne<DiscordPendingQuestionRow>(db, `INSERT INTO discord_pending_questions
           (session_id, question, options_json, multi_select, parent_session_id, ts, kind, provider_request_id, human_action)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
         RETURNING *`, [input.session_id,
        input.question,
        JSON.stringify(normalized),
        input.multiSelect ? 1 : 0,
        input.parentSessionId ?? null,
        ts,
        input.kind ?? "question",
        input.providerRequestId ?? null,
        input.human_action ?? null]);
      if (!row) throw new Error("discord_pending_question_insert_failed");
      return row;
    },
    async setDiscordMessageId(id, discordMessageId, discordChannelId) {
      await db.exec(`UPDATE discord_pending_questions SET discord_message_id = ?, discord_channel_id = ? WHERE id = ?`, [discordMessageId, discordChannelId ?? null, id]);
    },
    async appendQuestionNotice(id, notice) {
      const row = await this.findById(id);
      if (!row) return null;
      const question = row.question.includes(notice) ? row.question : `${row.question}\n\n${notice}`;
      await db.exec("UPDATE discord_pending_questions SET question = ? WHERE id = ?", [question, id]);
      return this.findById(id);
    },
    async markAnswered(id, answerIndex, answerText) {
      const result = await db.exec(`UPDATE discord_pending_questions
         SET answered_at = ?, answer_index = ?, answer_text = ?
         WHERE id = ? AND answered_at IS NULL AND closed_at IS NULL`, [nowSec(), answerIndex, answerText, id]);
      if (result.changes === 0) throw new Error("question_closed_or_missing");
    },
    async markAnsweredMulti(id, answerIndices, answerText) {
      const result = await db.exec(`UPDATE discord_pending_questions
         SET answered_at = ?, answer_index = ?, answer_indices_json = ?, answer_text = ?
         WHERE id = ? AND answered_at IS NULL AND closed_at IS NULL`, [nowSec(), answerIndices[0] ?? null, JSON.stringify(answerIndices), answerText, id]);
      if (result.changes === 0) throw new Error("question_closed_or_missing");
    },
    async markAnsweredOther(id, answerText) {
      const result = await db.exec(`UPDATE discord_pending_questions
         SET answered_at = ?, answer_index = NULL, answer_text = ?
         WHERE id = ? AND answered_at IS NULL AND closed_at IS NULL`, [nowSec(), answerText, id]);
      if (result.changes === 0) throw new Error("question_closed_or_missing");
    },
    async markEscalated(id) {
      // 未回答かつ未エスカレーションのときだけ立てる。 changes で「今回上げた」を判定し、
      // 明示エスカレーションと自動エスカレーションの競合で二重配信しない。
      const info = await db.exec(`UPDATE discord_pending_questions
         SET escalated_at = ?
         WHERE id = ? AND answered_at IS NULL AND closed_at IS NULL AND escalated_at IS NULL`, [nowSec(), id]);
      return Number(info.changes) > 0;
    },
    async listStaleParentRelayed(olderThanTs, limit) {
      return await db.query<DiscordPendingQuestionRow>(`SELECT * FROM discord_pending_questions
           WHERE parent_session_id IS NOT NULL
             AND answered_at IS NULL AND closed_at IS NULL
             AND escalated_at IS NULL
             AND ts <= ?
           ORDER BY ts ASC LIMIT ?`, [olderThanTs, limit]);
    },
    async markResolvedLocally(id) {
      await db.exec(`UPDATE discord_pending_questions
         SET answered_at = ?, answer_index = NULL, answer_text = '(resolved locally)'
         WHERE id = ? AND answered_at IS NULL AND closed_at IS NULL`, [nowSec(), id]);
    },
    async findById(id) {
      return (
        (await queryOne<DiscordPendingQuestionRow>(db, "SELECT * FROM discord_pending_questions WHERE id = ?", [id])) ?? null
      );
    },
    async findLatestUnanswered(sessionId) {
      return (
        (await queryOne<DiscordPendingQuestionRow>(db, `SELECT * FROM discord_pending_questions
             WHERE session_id = ? AND answered_at IS NULL AND closed_at IS NULL
             ORDER BY id DESC LIMIT 1`, [sessionId])) ?? null
      );
    },
    async listUnanswered(sessionId) {
      return await db.query<DiscordPendingQuestionRow>(`SELECT * FROM discord_pending_questions
           WHERE session_id = ? AND answered_at IS NULL AND closed_at IS NULL
           ORDER BY id ASC`, [sessionId]);
    },
    async findUnansweredByQuestion(sessionId, question) {
      return (
        (await queryOne<DiscordPendingQuestionRow>(db, `SELECT * FROM discord_pending_questions
             WHERE session_id = ? AND question = ? AND answered_at IS NULL AND closed_at IS NULL
             ORDER BY id DESC LIMIT 1`, [sessionId, question])) ?? null
      );
    },
    async findRecentlyAnsweredByQuestion(sessionId, question, sinceTs) {
      return (
        (await queryOne<DiscordPendingQuestionRow>(db, `SELECT * FROM discord_pending_questions
             WHERE session_id = ? AND question = ?
               AND answered_at IS NOT NULL AND answered_at >= ?
             ORDER BY id DESC LIMIT 1`, [sessionId, question, sinceTs])) ?? null
      );
    },
    async listAnsweredBySession(sessionId, limit = 10) {
      return await db.query<DiscordPendingQuestionRow>(`SELECT * FROM discord_pending_questions
           WHERE session_id = ? AND answered_at IS NOT NULL
           ORDER BY answered_at DESC, id DESC LIMIT ?`, [sessionId, limit]);
    },
  };
}
