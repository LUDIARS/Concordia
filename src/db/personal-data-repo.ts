/**
 * 中央に保存した「人の発言の本文」と「人についての行」を、発言単位・人単位で消す / 書き出す SQL。
 *
 * 対象は Cc 本体の DB (spec/data/log-retention.md §1 の表のうち DB の行):
 * - 発言の本文: `chat_messages` / `session_messages` (inject) / `session_events` (inject) / `conversation_inputs`
 * - 人についての行: `staff_members` / `participants` / `requester_profiles` / `consultation_intakes` /
 *   `personal_budget_people` (+ 月間使用量・台帳) / `bounty_reporters` (+ その人の報告の原文) /
 *   `subsidiary_requests` / `private_consultations` / `hideouts` / `chat_message_reactions` /
 *   `team_discussion_messages` / `knowledge_search_requests` / `github_actors`
 * - 相談の依頼者の ID: `sessions.metadata` (`discord_requester_user_id` / `consult_api.requester` / `personal_budget_requester`)、
 *   `consult_intake_vouchers`、 止めた依頼者の印 (`consult_requester_blocks` / `consult_requester_block_marks`)
 * - 組織キー予算の表 (`org_budget_*`、 org-budget-personal-data-repo)。 依頼者を HMAC でしか持たないので、
 *   本人の ID から全部の鍵の版で作った HMAC (`requesterHmacs`) で引く (spec/feature/org-key-budget.md §10.4)。
 *
 * 発言単位の削除 (Discord で消された発言への追随) は本文だけを消し、 行と参照は残す。
 * 人単位の削除は本文に加えて platform のユーザー ID・メッセージ ID も行から落とし、 人についての行は消す。
 * どちらも実行の記録 (種別・platform・件数だけ) を `privacy_erasure_log` に残す。
 *
 * SRP: 個人データの消去・書き出しの SQL だけ。 いつ消すか (イベント・API) は呼び出し側、 期限での消去は
 * retention-expiry-repo。
 */

import type Database from "better-sqlite3";

import { ConsultRequesterBlocksRepo, type RetainedBlockMark } from "./consult-requester-blocks-repo.js";
import { ORG_BUDGET_PERSON_STORES, OrgBudgetPersonalDataRepo } from "./org-budget-personal-data-repo.js";

import {
  assertPersonId,
  assertPlatformId,
  changes,
  markRedacted,
  parseJson,
  REDACTED_PERSON_ERASED,
  REDACTED_SOURCE_DELETED,
  sourceIsPerson,
  sourceMatchesDiscordMessage,
  tableExists,
  type PersonPlatform,
} from "./personal-data-sql.js";

export { isPersonId, isPlatformId, type PersonPlatform } from "./personal-data-sql.js";

export interface MessageRedactionCounts {
  chat_messages: number;
  session_messages: number;
  session_events: number;
  conversation_inputs: number;
  discord_message_map: number;
}

/** 人単位の削除で触った件数 (表ごと)。 */
export type PersonEraseCounts = Record<PersonStore, number>;

export interface PersonDataExport {
  platform: PersonPlatform;
  platform_user_id: string;
  exported_at: string;
  stores: Record<PersonStore, Array<Record<string, unknown>>>;
  /** 引けなかった保管庫 (HMAC の鍵が読み込まれていないときの組織キー予算の表と止めた依頼者の印)。 */
  incomplete: string[];
}

/** 人単位の削除の結果。 */
export interface PersonEraseReport {
  counts: PersonEraseCounts;
  /** 削除の後も残した印 (規約違反で止めた依頼者の HMAC と理由の種類。 持ち主の判断 D12)。 */
  retained: RetainedBlockMark[];
  /** 届かなかった保管庫 (HMAC の鍵が読み込まれていないとき)。 */
  incomplete: string[];
}

export interface PersonalDataRepoOptions {
  /**
   * 本人の ID から、 持っている全部の鍵の版で作った依頼者の HMAC (spec/feature/org-key-budget.md §10.2)。
   * 受付の ID の形でなければ空。 鍵が読み込まれていなければ null (組織キー予算の表は引けない)。
   */
  requesterHmacs?: (platform: "discord" | "slack", userId: string) => string[] | null;
}

/** 鍵が無くて HMAC の行を引けない保管庫。 */
const HMAC_STORES = ["consult_requester_blocks (HMAC の印)", ...ORG_BUDGET_PERSON_STORES] as const;

/** 人単位で書き出し・削除する保管庫。 並びは spec/data/log-retention.md §4.2 の表と同じ。 */
export const PERSON_STORES = [
  "chat_messages",
  "session_messages",
  "session_events",
  "conversation_inputs",
  "chat_message_reactions",
  "team_discussion_messages",
  "subsidiary_requests",
  "knowledge_search_requests",
  "staff_members",
  "participants",
  "requester_profiles",
  "consultation_intakes",
  "personal_budget_people",
  "bounty_reporters",
  "private_consultations",
  "hideouts",
  "github_actors",
  "sessions",
  "consult_intake_vouchers",
  "consult_requester_blocks",
  ...ORG_BUDGET_PERSON_STORES,
] as const;
export type PersonStore = (typeof PERSON_STORES)[number];

/** platform / platform_user_id 列で人を引く表。 SQL へ埋めるので固定値だけ。 */
const PLATFORM_KEYED_TABLES = ["staff_members", "participants", "requester_profiles", "consultation_intakes"] as const;
type PlatformKeyedTable = (typeof PLATFORM_KEYED_TABLES)[number];

/** 人単位の削除で metadata から落とす platform の ID。 */
const CHAT_ID_PATHS = ["$.discord_user_id", "$.slack_user_id", "$.discord_message_id"] as const;
const SESSION_MESSAGE_ID_PATHS = ["$.inject_source"] as const;

function emptyCounts(): PersonEraseCounts {
  return Object.fromEntries(PERSON_STORES.map((store) => [store, 0])) as PersonEraseCounts;
}

function emptyExport(): Record<PersonStore, Array<Record<string, unknown>>> {
  return Object.fromEntries(PERSON_STORES.map((store) => [store, []])) as unknown as Record<PersonStore, Array<Record<string, unknown>>>;
}

/** sessions.metadata のうち、 依頼者の生の ID を持つ項目 (spec/feature/org-key-budget.md §10.4・§13)。 */
function sessionRequesterPaths(metadata: Record<string, unknown> | null, platform: "discord" | "slack", userId: string): string[] {
  if (!metadata) return [];
  const paths: string[] = [];
  if (platform === "discord" && metadata.discord_requester_user_id === userId) paths.push("$.discord_requester_user_id");
  const inherited = metadata.personal_budget_requester as Record<string, unknown> | undefined;
  if (platform === "discord" && inherited && typeof inherited === "object" && inherited.discordUserId === userId) paths.push("$.personal_budget_requester");
  const consult = metadata.consult_api as Record<string, unknown> | undefined;
  const requester = consult && typeof consult === "object" ? consult.requester as Record<string, unknown> | undefined : undefined;
  if (requester && typeof requester === "object" && requester.platform === platform && requester.id === userId) paths.push("$.consult_api.requester");
  return paths;
}

export class PersonalDataRepo {
  constructor(private readonly db: Database.Database, private readonly options: PersonalDataRepoOptions = {}) {}

  /**
   * Discord で消された発言 (同じチャンネルの 1 件以上) の本文を消す。何度呼んでも同じ結果になる。
   * MessageDelete / MessageDeleteBulk の追随に使う (spec/data/log-retention.md §4.1)。
   */
  redactDiscordMessages(input: { channelId: string; messageIds: readonly string[] }, nowMs: number = Date.now()): MessageRedactionCounts {
    assertPlatformId("channel id", input.channelId);
    const ids = [...new Set(input.messageIds)];
    for (const id of ids) assertPlatformId("message id", id);
    const counts: MessageRedactionCounts = {
      chat_messages: 0, session_messages: 0, session_events: 0, conversation_inputs: 0, discord_message_map: 0,
    };
    if (ids.length === 0) return counts;
    const idSet = new Set(ids);
    const placeholders = ids.map(() => "?").join(", ");
    const now = Math.floor(nowMs);
    // 全件走査を避けるため、 source の末尾 (`:<message id>"`) で SQL 側を先に絞る。 ID は英数字だけと検証済み。
    const sourceSuffixes = (column: string, key: string): { sql: string; args: string[] } => ({
      sql: ids.map(() => `${column} LIKE ?`).join(" OR "),
      args: ids.map((id) => `%"${key}":"discord:%:${id}"%`),
    });

    this.db.transaction(() => {
      counts.chat_messages = changes(this.db.prepare(
        `UPDATE chat_messages SET text = '', metadata = ${markRedacted("metadata")}
          WHERE json_valid(metadata) AND json_extract(metadata, '$.discord_message_id') IN (${placeholders})
            AND (text <> '' OR json_extract(metadata, '$.redacted') IS NULL)`,
      ).run(REDACTED_SOURCE_DELETED, now, ...ids));

      const smFilter = sourceSuffixes("metadata", "inject_source");
      const sessionMessageIds = (this.db.prepare(
        `SELECT id, metadata FROM session_messages
          WHERE author_platform = 'discord' AND (content <> '' OR attachments IS NOT NULL) AND (${smFilter.sql})`,
      ).all(...smFilter.args) as Array<{ id: number; metadata: string | null }>)
        .filter((row) => sourceMatchesDiscordMessage(parseJson(row.metadata)?.inject_source, input.channelId, idSet))
        .map((row) => row.id);
      counts.session_messages = this.redactSessionMessages(sessionMessageIds, REDACTED_SOURCE_DELETED, now);

      const evFilter = sourceSuffixes("payload", "source");
      const eventIds = (this.db.prepare(
        `SELECT id, payload FROM session_events WHERE kind = 'inject' AND (${evFilter.sql})`,
      ).all(...evFilter.args) as Array<{ id: number; payload: string }>)
        .filter((row) => {
          const payload = parseJson(row.payload);
          return payload !== null && payload.text !== "" && sourceMatchesDiscordMessage(payload.source, input.channelId, idSet);
        })
        .map((row) => row.id);
      counts.session_events = this.redactInjectEvents(eventIds, REDACTED_SOURCE_DELETED, now);

      counts.conversation_inputs = changes(this.db.prepare(
        `UPDATE conversation_inputs SET text = NULL, updated_at = ?
          WHERE platform_message_id IN (${placeholders}) AND text IS NOT NULL
            AND conversation_id IN (SELECT conversation_id FROM conversations WHERE platform = 'discord')`,
      ).run(now, ...ids));

      counts.discord_message_map = changes(this.db.prepare(
        `DELETE FROM discord_message_map WHERE discord_message_id IN (${placeholders})`,
      ).run(...ids));

      // 保存していない発言の削除 (大半) では記録を増やさない。
      if (Object.values(counts).some((n) => n > 0)) this.recordErasure("message_delete", "discord", { ...counts }, now);
    })();
    return counts;
  }

  /** その人の発言と、その人についての行をすべて書き出す (本人からの開示の求めに使う)。 */
  exportPerson(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): PersonDataExport {
    assertPersonId(platform, userId);
    const stores = emptyExport();
    if (platform === "github") {
      stores.github_actors = this.db.prepare(`SELECT * FROM github_actors WHERE login = ?`).all(userId) as Array<Record<string, unknown>>;
      return { platform, platform_user_id: userId, exported_at: new Date(nowMs).toISOString(), stores, incomplete: [] };
    }
    stores.chat_messages = this.db.prepare(
      `SELECT id, channel, session_id, author_label, ts, text, in_reply_to, metadata FROM chat_messages
        WHERE json_valid(metadata) AND json_extract(metadata, '$.${platform}_user_id') = ? ORDER BY id`,
    ).all(userId) as Array<Record<string, unknown>>;
    stores.session_messages = this.personSessionMessages(platform, userId).map(({ id }) => this.db.prepare(
      `SELECT id, session_id, ts, edited_ts, author_label, content, attachments, metadata FROM session_messages WHERE id = ?`,
    ).get(id) as Record<string, unknown>);
    stores.session_events = this.personInjectEvents(platform, userId).map(({ id }) =>
      this.db.prepare(`SELECT id, session_id, ts, kind, payload FROM session_events WHERE id = ?`).get(id) as Record<string, unknown>);
    stores.conversation_inputs = this.db.prepare(
      `SELECT i.id, i.conversation_id, i.platform_message_id, i.author_label, i.intent, i.text, i.state, i.created_at
         FROM conversation_inputs i JOIN conversations c ON c.conversation_id = i.conversation_id
        WHERE c.platform = ? AND i.author_id = ? ORDER BY i.id`,
    ).all(platform, userId) as Array<Record<string, unknown>>;
    stores.subsidiary_requests = this.db.prepare(
      `SELECT id, subsidiary_id, user_label, instruction, decision, reason, created_at FROM subsidiary_requests
        WHERE platform = ? AND platform_user_id = ? ORDER BY created_at`,
    ).all(platform, userId) as Array<Record<string, unknown>>;
    for (const table of PLATFORM_KEYED_TABLES) stores[table] = this.rowsOf(table, platform, userId);
    stores.personal_budget_people = this.db.prepare(
      `SELECT p.*, (SELECT json_group_array(json_object('period', u.period, 'used_tokens', u.used_tokens))
                      FROM personal_budget_monthly_usage u WHERE u.person_id = p.id) AS monthly_usage,
              (SELECT json_group_array(json_object('entry_type', l.entry_type, 'tokens', l.tokens, 'reason', l.reason, 'created_at', l.created_at))
                 FROM personal_budget_ledger l WHERE l.person_id = p.id) AS ledger
         FROM personal_budget_people p WHERE p.platform = ? AND p.platform_user_id = ?`,
    ).all(platform, userId) as Array<Record<string, unknown>>;
    stores.bounty_reporters = this.db.prepare(
      `SELECT r.*, (SELECT json_group_array(json_object('id', b.id, 'what_happened', b.what_happened, 'repro_steps', b.repro_steps,
                                                       'status', b.status, 'received_at', b.received_at))
                      FROM bounty_reports b WHERE b.reporter_id = r.id) AS reports
         FROM bounty_reporters r WHERE r.platform = ? AND r.platform_user_id = ?`,
    ).all(platform, userId) as Array<Record<string, unknown>>;
    if (platform === "discord") {
      stores.chat_message_reactions = this.db.prepare(
        `SELECT message_id, kind, ts FROM chat_message_reactions WHERE discord_user_id = ? ORDER BY id`,
      ).all(userId) as Array<Record<string, unknown>>;
      stores.team_discussion_messages = this.db.prepare(
        `SELECT team_id, channel_id, message_id, content, revision FROM team_discussion_messages WHERE author_id = ?`,
      ).all(userId) as Array<Record<string, unknown>>;
      stores.private_consultations = this.db.prepare(
        `SELECT id, department_id, status, intake_json, created_at, closed_at FROM private_consultations WHERE requester_user_id = ?`,
      ).all(userId) as Array<Record<string, unknown>>;
      stores.hideouts = this.db.prepare(`SELECT id, status, pending_json FROM hideouts WHERE requester_id = ?`)
        .all(userId) as Array<Record<string, unknown>>;
    }
    if (platform === "slack" && tableExists(this.db, "knowledge_search_requests")) {
      stores.knowledge_search_requests = this.db.prepare(
        `SELECT id, channel, query, state, received_at FROM knowledge_search_requests WHERE user_id = ? ORDER BY id`,
      ).all(userId) as Array<Record<string, unknown>>;
    }
    stores.sessions = this.personSessions(platform, userId)
      .map((row) => ({ session_id: row.id, started_at: row.started_at, keys: row.paths.map((path) => path.slice(2)) }));
    stores.consult_intake_vouchers = this.db.prepare(
      `SELECT created_at, expires_at, redeemed_at FROM consult_intake_vouchers WHERE platform = ? AND requester_id = ? ORDER BY created_at`,
    ).all(platform, userId) as Array<Record<string, unknown>>;
    const hmacs = this.requesterHmacs(platform, userId);
    stores.consult_requester_blocks = new ConsultRequesterBlocksRepo(this.db).exportForPerson(platform, userId, hmacs ?? []);
    Object.assign(stores, new OrgBudgetPersonalDataRepo(this.db).exportByHmacs(hmacs ?? []));
    return { platform, platform_user_id: userId, exported_at: new Date(nowMs).toISOString(), stores, incomplete: hmacs === null ? [...HMAC_STORES] : [] };
  }

  /**
   * その人の発言の本文と platform の ID を消し、 その人についての行を消す。
   * 1 トランザクションで行い、途中で失敗したら何も変えない。 何度呼んでも同じ結果になる
   * (2 回目は対象が見つからず 0 件。 消した印の時刻は最初のまま)。
   */
  erasePerson(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): PersonEraseCounts {
    return this.erasePersonWithReport(platform, userId, nowMs).counts;
  }

  /** erasePerson に、 削除の後も残した印と、 届かなかった保管庫を足して返す (`/v1/privacy` の応答に使う)。 */
  erasePersonWithReport(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): PersonEraseReport {
    assertPersonId(platform, userId);
    const now = Math.floor(nowMs);
    return this.db.transaction((): PersonEraseReport => {
      const counts = emptyCounts();
      if (platform === "github") {
        counts.github_actors = changes(this.db.prepare(`DELETE FROM github_actors WHERE login = ?`).run(userId));
        this.recordErasure("person_erase", platform, counts, now);
        return { counts, retained: [], incomplete: [] };
      }
      counts.chat_messages = changes(this.db.prepare(
        `UPDATE chat_messages SET text = '', author_label = '', metadata = ${markRedacted("metadata", CHAT_ID_PATHS)}
          WHERE json_valid(metadata) AND json_extract(metadata, '$.${platform}_user_id') = ?`,
      ).run(REDACTED_PERSON_ERASED, now, userId));
      counts.session_messages = this.redactSessionMessages(
        this.personSessionMessages(platform, userId).map(({ id }) => id), REDACTED_PERSON_ERASED, now, { erasePerson: true },
      );
      counts.session_events = this.redactInjectEvents(
        this.personInjectEvents(platform, userId).map(({ id }) => id), REDACTED_PERSON_ERASED, now, { erasePerson: true },
      );
      // author_id は NOT NULL、 platform_message_id は会話内で一意なので、 行ごとの値に置き換えて ID を落とす。
      counts.conversation_inputs = changes(this.db.prepare(
        `UPDATE conversation_inputs
            SET text = NULL, author_label = NULL, author_id = 'redacted', platform_message_id = 'redacted:' || id, updated_at = ?
          WHERE author_id = ? AND conversation_id IN (SELECT conversation_id FROM conversations WHERE platform = ?)`,
      ).run(now, userId, platform));
      counts.subsidiary_requests = changes(this.db.prepare(
        `UPDATE subsidiary_requests SET instruction = '', guard_raw = '', user_label = '', platform_user_id = 'redacted'
          WHERE platform = ? AND platform_user_id = ?`,
      ).run(platform, userId));
      for (const table of PLATFORM_KEYED_TABLES) counts[table] = this.deleteRowsOf(table, platform, userId);
      counts.personal_budget_people = this.erasePersonalBudget(platform, userId);
      counts.bounty_reporters = this.eraseBountyReporter(platform, userId);
      if (platform === "discord") {
        counts.chat_message_reactions = changes(this.db.prepare(`DELETE FROM chat_message_reactions WHERE discord_user_id = ?`).run(userId));
        counts.team_discussion_messages = changes(this.db.prepare(
          `UPDATE team_discussion_messages SET content = '', author_id = 'redacted' WHERE author_id = ?`,
        ).run(userId));
        counts.private_consultations = changes(this.db.prepare(
          `UPDATE private_consultations SET intake_json = '{}', requester_user_id = 'redacted', updated_at = ? WHERE requester_user_id = ?`,
        ).run(now, userId));
        counts.hideouts = changes(this.db.prepare(
          `UPDATE hideouts SET requester_id = 'redacted', pending_json = NULL WHERE requester_id = ?`,
        ).run(userId));
      }
      if (platform === "slack" && tableExists(this.db, "knowledge_search_requests")) {
        counts.knowledge_search_requests = changes(this.db.prepare(
          `UPDATE knowledge_search_requests SET query = '', trial_context = NULL, user_id = NULL WHERE user_id = ?`,
        ).run(userId));
      }
      for (const row of this.personSessions(platform, userId)) {
        counts.sessions += changes(this.db.prepare(
          `UPDATE sessions SET metadata = json_remove(metadata, ${row.paths.map(() => "?").join(", ")}) WHERE id = ?`,
        ).run(...row.paths, row.id));
      }
      counts.consult_intake_vouchers = changes(this.db.prepare(
        `DELETE FROM consult_intake_vouchers WHERE platform = ? AND requester_id = ?`,
      ).run(platform, userId));
      const hmacs = this.requesterHmacs(platform, userId);
      const blocks = new ConsultRequesterBlocksRepo(this.db).eraseForPerson(platform, userId, hmacs ?? [], now);
      counts.consult_requester_blocks = blocks.changed;
      Object.assign(counts, new OrgBudgetPersonalDataRepo(this.db).eraseByHmacs(hmacs ?? []));
      this.recordErasure("person_erase", platform, counts, now);
      return { counts, retained: blocks.retained, incomplete: hmacs === null ? [...HMAC_STORES] : [] };
    })();
  }

  private requesterHmacs(platform: "discord" | "slack", userId: string): string[] | null {
    return this.options.requesterHmacs ? this.options.requesterHmacs(platform, userId) : null;
  }

  /** 依頼者の生の ID を metadata に持つセッション。 ID は英数字だけと検証済みなので LIKE で先に絞る。 */
  private personSessions(platform: "discord" | "slack", userId: string): Array<{ id: string; started_at: number; paths: string[] }> {
    return (this.db.prepare(`SELECT id, started_at, metadata FROM sessions WHERE metadata LIKE ? ORDER BY started_at`)
      .all(`%${userId}%`) as Array<{ id: string; started_at: number; metadata: string | null }>)
      .map((row) => ({ id: row.id, started_at: row.started_at, paths: sessionRequesterPaths(parseJson(row.metadata), platform, userId) }))
      .filter((row) => row.paths.length > 0);
  }

  private erasePersonalBudget(platform: PersonPlatform, userId: string): number {
    const people = this.db.prepare(`SELECT id FROM personal_budget_people WHERE platform = ? AND platform_user_id = ?`)
      .all(platform, userId) as Array<{ id: string }>;
    for (const { id } of people) {
      this.db.prepare(`DELETE FROM personal_budget_monthly_usage WHERE person_id = ?`).run(id);
      this.db.prepare(`DELETE FROM personal_budget_session_seen WHERE person_id = ?`).run(id);
      this.db.prepare(`DELETE FROM personal_budget_ledger WHERE person_id = ?`).run(id);
      this.db.prepare(`DELETE FROM personal_budget_people WHERE id = ?`).run(id);
    }
    return people.length;
  }

  private eraseBountyReporter(platform: PersonPlatform, userId: string): number {
    const reporters = this.db.prepare(`SELECT id FROM bounty_reporters WHERE platform = ? AND platform_user_id = ?`)
      .all(platform, userId) as Array<{ id: string }>;
    for (const { id } of reporters) {
      // 報告そのもの (修正の記録) は残し、 その人が書いた原文と、 その人への参照を外す。
      this.db.prepare(
        `UPDATE bounty_reports SET what_happened = '', repro_steps = '', intake_ref_json = '{}', reporter_id = NULL
          WHERE reporter_id = ?`,
      ).run(id);
      this.db.prepare(`UPDATE bounty_reports SET recipient_reporter_id = NULL WHERE recipient_reporter_id = ?`).run(id);
      this.db.prepare(`DELETE FROM bounty_reporters WHERE id = ?`).run(id);
    }
    return reporters.length;
  }

  private personSessionMessages(platform: PersonPlatform, userId: string): Array<{ id: number }> {
    return (this.db.prepare(
      `SELECT id, metadata FROM session_messages WHERE author_platform = ? AND metadata LIKE ?`,
    ).all(platform, `%"inject_source":"${platform}:${userId}%`) as Array<{ id: number; metadata: string | null }>)
      .filter((row) => sourceIsPerson(parseJson(row.metadata)?.inject_source, platform, userId))
      .map(({ id }) => ({ id }));
  }

  private personInjectEvents(platform: PersonPlatform, userId: string): Array<{ id: number }> {
    return (this.db.prepare(
      `SELECT id, payload FROM session_events WHERE kind = 'inject' AND payload LIKE ?`,
    ).all(`%"source":"${platform}:${userId}%`) as Array<{ id: number; payload: string }>)
      .filter((row) => sourceIsPerson(parseJson(row.payload)?.source, platform, userId))
      .map(({ id }) => ({ id }));
  }

  private redactSessionMessages(ids: readonly number[], reason: string, now: number, options: { erasePerson?: boolean } = {}): number {
    // 人単位の削除では発言者名と inject_source (platform のユーザー ID・メッセージ ID) も落とす。
    const metadata = options.erasePerson ? markRedacted("metadata", SESSION_MESSAGE_ID_PATHS) : markRedacted("metadata");
    const update = this.db.prepare(
      `UPDATE session_messages
          SET content = '', embeds = NULL, attachments = NULL,
              author_label = CASE WHEN ? THEN '' ELSE author_label END,
              metadata = ${metadata}
        WHERE id = ?`,
    );
    let changed = 0;
    for (const id of ids) changed += changes(update.run(options.erasePerson ? 1 : 0, reason, now, id));
    return changed;
  }

  private redactInjectEvents(ids: readonly number[], reason: string, now: number, options: { erasePerson?: boolean } = {}): number {
    // 人単位の削除では source に入った platform ID も落とす (発言単位の削除では誰の発言かの参照は残す)。
    const update = this.db.prepare(
      `UPDATE session_events
          SET payload = json_set(
                CASE WHEN json_valid(payload) THEN payload ELSE '{}' END,
                '$.text', '', '$.source', CASE WHEN ? THEN 'redacted' ELSE json_extract(payload, '$.source') END,
                '$.redacted', COALESCE(json_extract(payload, '$.redacted'), ?),
                '$.redacted_at', COALESCE(json_extract(payload, '$.redacted_at'), ?))
        WHERE id = ?`,
    );
    let changed = 0;
    for (const id of ids) changed += changes(update.run(options.erasePerson ? 1 : 0, reason, now, id));
    return changed;
  }

  private rowsOf(table: PlatformKeyedTable, platform: PersonPlatform, userId: string): Array<Record<string, unknown>> {
    return this.db.prepare(`SELECT * FROM ${table} WHERE platform = ? AND platform_user_id = ?`)
      .all(platform, userId) as Array<Record<string, unknown>>;
  }

  private deleteRowsOf(table: PlatformKeyedTable, platform: PersonPlatform, userId: string): number {
    return changes(this.db.prepare(`DELETE FROM ${table} WHERE platform = ? AND platform_user_id = ?`).run(platform, userId));
  }

  /** 消去の実行記録。 種別・platform・件数だけを残し、 本文と platform のユーザー ID は持たない。 */
  private recordErasure(kind: "person_erase" | "message_delete", platform: PersonPlatform, counts: object, now: number): void {
    this.db.prepare(`INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES (?, ?, ?, ?)`)
      .run(kind, platform, JSON.stringify(counts), now);
  }
}
