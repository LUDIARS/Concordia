/**
 * 中央に保存した「人の発言の本文」と「人についての行」を、発言単位・人単位で消す / 書き出す SQL。
 *
 * 対象は Cc 本体の DB (spec/data/log-retention.md §1 の表のうち DB の行):
 * - 発言の本文: `chat_messages` / `session_messages` (inject) / `session_events` (inject) / `conversation_inputs`
 * - 人についての行: `staff_members` / `participants` / `requester_profiles` / `consultation_intakes` /
 *   `bounty_reporters` (+ その人の報告の原文) /
 *   `subsidiary_requests` / `private_consultations` / `hideouts` / `chat_message_reactions` /
 *   `team_discussion_messages` / `knowledge_search_requests` / `github_actors`
 * - 相談の依頼者の ID: `sessions.metadata` (`discord_requester_user_id` / `consult_api.requester`)、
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

import { dialectOf } from "./port/dialect.js";
import { inWriteTransaction, queryOne } from "./port/db-port.js";
import { hasTable } from "./port/schema-introspection.js";
import type { DbQueryable } from "./port/types.js";

import type { RetainedBlockMark } from "./consult-requester-blocks-repo.js";
import { eraseConsultBlocksForPerson, exportConsultBlocksForPerson } from "./consult-requester-blocks-person.js";
import { ORG_BUDGET_PERSON_STORES, OrgBudgetPersonalDataRepo } from "./org-budget-personal-data-repo.js";

import {
  assertPersonId,
  assertPlatformId,
  markRedacted,
  parseJson,
  REDACTED_PERSON_ERASED,
  REDACTED_SOURCE_DELETED,
  sourceIsPerson,
  sourceMatchesDiscordMessage,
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
  const consult = metadata.consult_api as Record<string, unknown> | undefined;
  const requester = consult && typeof consult === "object" ? consult.requester as Record<string, unknown> | undefined : undefined;
  if (requester && typeof requester === "object" && requester.platform === platform && requester.id === userId) paths.push("$.consult_api.requester");
  return paths;
}

export class PersonalDataRepo {
  constructor(private readonly db: DbQueryable, private readonly options: PersonalDataRepoOptions = {}) {}

  /**
   * Discord で消された発言 (同じチャンネルの 1 件以上) の本文を消す。何度呼んでも同じ結果になる。
   * MessageDelete / MessageDeleteBulk の追随に使う (spec/data/log-retention.md §4.1)。
   */
  async redactDiscordMessages(input: { channelId: string; messageIds: readonly string[] }, nowMs: number = Date.now()): Promise<MessageRedactionCounts> {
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

    const d = dialectOf(this.db);
    await inWriteTransaction(this.db, async (tx) => {
      counts.chat_messages = (await tx.exec(
        `UPDATE chat_messages SET text = '', metadata = ${markRedacted(d, "metadata")}
          WHERE ${d.jsonValid("metadata")} AND ${d.jsonText("metadata", "$.discord_message_id")} IN (${placeholders})
            AND (text <> '' OR ${d.jsonText("metadata", "$.redacted")} IS NULL)`,
        [REDACTED_SOURCE_DELETED, now, ...ids],
      )).changes;

      const smFilter = sourceSuffixes("metadata", "inject_source");
      const sessionMessageIds = (await tx.query<{ id: number; metadata: string | null }>(
        `SELECT id, metadata FROM session_messages
          WHERE author_platform = 'discord' AND (content <> '' OR attachments IS NOT NULL) AND (${smFilter.sql})`,
        smFilter.args,
      ))
        .filter((row) => sourceMatchesDiscordMessage(parseJson(row.metadata)?.inject_source, input.channelId, idSet))
        .map((row) => row.id);
      counts.session_messages = await redactSessionMessages(tx, sessionMessageIds, REDACTED_SOURCE_DELETED, now);

      const evFilter = sourceSuffixes("payload", "source");
      const eventIds = (await tx.query<{ id: number; payload: string }>(
        `SELECT id, payload FROM session_events WHERE kind = 'inject' AND (${evFilter.sql})`,
        evFilter.args,
      ))
        .filter((row) => {
          const payload = parseJson(row.payload);
          return payload !== null && payload.text !== "" && sourceMatchesDiscordMessage(payload.source, input.channelId, idSet);
        })
        .map((row) => row.id);
      counts.session_events = await redactInjectEvents(tx, eventIds, REDACTED_SOURCE_DELETED, now);

      counts.conversation_inputs = (await tx.exec(
        `UPDATE conversation_inputs SET text = NULL, updated_at = ?
          WHERE platform_message_id IN (${placeholders}) AND text IS NOT NULL
            AND conversation_id IN (SELECT conversation_id FROM conversations WHERE platform = 'discord')`,
        [now, ...ids],
      )).changes;

      counts.discord_message_map = (await tx.exec(
        `DELETE FROM discord_message_map WHERE discord_message_id IN (${placeholders})`, ids,
      )).changes;

      // 保存していない発言の削除 (大半) では記録を増やさない。
      if (Object.values(counts).some((n) => n > 0)) await recordErasure(tx, "message_delete", "discord", { ...counts }, now);
    });
    return counts;
  }

  /** その人の発言と、その人についての行をすべて書き出す (本人からの開示の求めに使う)。 */
  async exportPerson(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): Promise<PersonDataExport> {
    assertPersonId(platform, userId);
    const stores = emptyExport();
    if (platform === "github") {
      stores.github_actors = await this.db.query(`SELECT * FROM github_actors WHERE login = ?`, [userId]);
      return { platform, platform_user_id: userId, exported_at: new Date(nowMs).toISOString(), stores, incomplete: [] };
    }
    const hmacs = this.requesterHmacs(platform, userId);
    const db = this.db;
    const d = dialectOf(db);
    stores.chat_messages = await db.query(
      `SELECT id, channel, session_id, author_label, ts, text, in_reply_to, metadata FROM chat_messages
        WHERE ${d.jsonValid("metadata")} AND ${d.jsonText("metadata", `$.${platform}_user_id`)} = ? ORDER BY id`,
      [userId],
    );
    for (const { id } of await personSessionMessages(db, platform, userId)) {
      const row = await queryOne(db,
        `SELECT id, session_id, ts, edited_ts, author_label, content, attachments, metadata FROM session_messages WHERE id = ?`, [id]);
      if (row) stores.session_messages.push(row);
    }
    for (const { id } of await personInjectEvents(db, platform, userId)) {
      const row = await queryOne(db, `SELECT id, session_id, ts, kind, payload FROM session_events WHERE id = ?`, [id]);
      if (row) stores.session_events.push(row);
    }
    stores.conversation_inputs = await db.query(
      `SELECT i.id, i.conversation_id, i.platform_message_id, i.author_label, i.intent, i.text, i.state, i.created_at
         FROM conversation_inputs i JOIN conversations c ON c.conversation_id = i.conversation_id
        WHERE c.platform = ? AND i.author_id = ? ORDER BY i.id`,
      [platform, userId],
    );
    stores.subsidiary_requests = await db.query(
      `SELECT id, subsidiary_id, user_label, instruction, decision, reason, created_at FROM subsidiary_requests
        WHERE platform = ? AND platform_user_id = ? ORDER BY created_at`,
      [platform, userId],
    );
    for (const table of PLATFORM_KEYED_TABLES) {
      stores[table] = await db.query(`SELECT * FROM ${table} WHERE platform = ? AND platform_user_id = ?`, [platform, userId]);
    }
    stores.bounty_reporters = await db.query(
      `SELECT r.*, (SELECT ${d.jsonGroupArrayObject([
                        ["id", "b.id"], ["what_happened", "b.what_happened"], ["repro_steps", "b.repro_steps"],
                        ["status", "b.status"], ["received_at", "b.received_at"]])}
                      FROM bounty_reports b WHERE b.reporter_id = r.id) AS reports
         FROM bounty_reporters r WHERE r.platform = ? AND r.platform_user_id = ?`,
      [platform, userId],
    );
    if (platform === "discord") {
      stores.chat_message_reactions = await db.query(
        `SELECT message_id, kind, ts FROM chat_message_reactions WHERE discord_user_id = ? ORDER BY id`, [userId]);
      stores.team_discussion_messages = await db.query(
        `SELECT team_id, channel_id, message_id, content, revision FROM team_discussion_messages WHERE author_id = ?`, [userId]);
      stores.private_consultations = await db.query(
        `SELECT id, department_id, status, intake_json, created_at, closed_at FROM private_consultations WHERE requester_user_id = ?`, [userId]);
      stores.hideouts = await db.query(`SELECT id, status, pending_json FROM hideouts WHERE requester_id = ?`, [userId]);
    }
    if (platform === "slack" && await hasTable(db, "knowledge_search_requests")) {
      stores.knowledge_search_requests = await db.query(
        `SELECT id, channel, query, state, received_at FROM knowledge_search_requests WHERE user_id = ? ORDER BY id`, [userId]);
    }
    stores.sessions = (await personSessions(db, platform, userId))
      .map((row) => ({ session_id: row.id, started_at: row.started_at, keys: row.paths.map((path) => path.slice(2)) }));
    stores.consult_intake_vouchers = await db.query(
      `SELECT created_at, expires_at, redeemed_at FROM consult_intake_vouchers WHERE platform = ? AND requester_id = ? ORDER BY created_at`,
      [platform, userId],
    );
    stores.consult_requester_blocks = await exportConsultBlocksForPerson(db, platform, userId, hmacs ?? []);
    Object.assign(stores, await new OrgBudgetPersonalDataRepo(db).exportByHmacs(hmacs ?? []));
    return { platform, platform_user_id: userId, exported_at: new Date(nowMs).toISOString(), stores, incomplete: hmacs === null ? [...HMAC_STORES] : [] };
  }

  /**
   * その人の発言の本文と platform の ID を消し、 その人についての行を消す。
   * 1 トランザクションで行い、途中で失敗したら何も変えない。 何度呼んでも同じ結果になる
   * (2 回目は対象が見つからず 0 件。 消した印の時刻は最初のまま)。
   */
  async erasePerson(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): Promise<PersonEraseCounts> {
    return (await this.erasePersonWithReport(platform, userId, nowMs)).counts;
  }

  /** erasePerson に、 削除の後も残した印と、 届かなかった保管庫を足して返す (`/v1/privacy` の応答に使う)。 */
  async erasePersonWithReport(platform: PersonPlatform, userId: string, nowMs: number = Date.now()): Promise<PersonEraseReport> {
    assertPersonId(platform, userId);
    const now = Math.floor(nowMs);
    // HMAC は DB の外で作る (トランザクションの中では DB しか待たない)。
    const hmacs = platform === "github" ? null : this.requesterHmacs(platform, userId);
    return await inWriteTransaction(this.db, async (tx): Promise<PersonEraseReport> => {
      const d = dialectOf(tx);
      const counts = emptyCounts();
      if (platform === "github") {
        counts.github_actors = (await tx.exec(`DELETE FROM github_actors WHERE login = ?`, [userId])).changes;
        await recordErasure(tx, "person_erase", platform, counts, now);
        return { counts, retained: [], incomplete: [] };
      }
      counts.chat_messages = (await tx.exec(
        `UPDATE chat_messages SET text = '', author_label = '', metadata = ${markRedacted(d, "metadata", CHAT_ID_PATHS)}
          WHERE ${d.jsonValid("metadata")} AND ${d.jsonText("metadata", `$.${platform}_user_id`)} = ?`,
        [REDACTED_PERSON_ERASED, now, userId],
      )).changes;
      counts.session_messages = await redactSessionMessages(tx,
        (await personSessionMessages(tx, platform, userId)).map(({ id }) => id), REDACTED_PERSON_ERASED, now, { erasePerson: true },
      );
      counts.session_events = await redactInjectEvents(tx,
        (await personInjectEvents(tx, platform, userId)).map(({ id }) => id), REDACTED_PERSON_ERASED, now, { erasePerson: true },
      );
      // author_id は NOT NULL、 platform_message_id は会話内で一意なので、 行ごとの値に置き換えて ID を落とす。
      counts.conversation_inputs = (await tx.exec(
        `UPDATE conversation_inputs
            SET text = NULL, author_label = NULL, author_id = 'redacted', platform_message_id = 'redacted:' || id, updated_at = ?
          WHERE author_id = ? AND conversation_id IN (SELECT conversation_id FROM conversations WHERE platform = ?)`,
        [now, userId, platform],
      )).changes;
      counts.subsidiary_requests = (await tx.exec(
        `UPDATE subsidiary_requests SET instruction = '', guard_raw = '', user_label = '', platform_user_id = 'redacted'
          WHERE platform = ? AND platform_user_id = ?`,
        [platform, userId],
      )).changes;
      for (const table of PLATFORM_KEYED_TABLES) {
        counts[table] = (await tx.exec(`DELETE FROM ${table} WHERE platform = ? AND platform_user_id = ?`, [platform, userId])).changes;
      }
      counts.bounty_reporters = await eraseBountyReporter(tx, platform, userId);
      if (platform === "discord") {
        counts.chat_message_reactions = (await tx.exec(`DELETE FROM chat_message_reactions WHERE discord_user_id = ?`, [userId])).changes;
        counts.team_discussion_messages = (await tx.exec(
          `UPDATE team_discussion_messages SET content = '', author_id = 'redacted' WHERE author_id = ?`, [userId],
        )).changes;
        counts.private_consultations = (await tx.exec(
          `UPDATE private_consultations SET intake_json = '{}', requester_user_id = 'redacted', updated_at = ? WHERE requester_user_id = ?`,
          [now, userId],
        )).changes;
        counts.hideouts = (await tx.exec(
          `UPDATE hideouts SET requester_id = 'redacted', pending_json = NULL WHERE requester_id = ?`, [userId],
        )).changes;
      }
      if (platform === "slack" && await hasTable(tx, "knowledge_search_requests")) {
        counts.knowledge_search_requests = (await tx.exec(
          `UPDATE knowledge_search_requests SET query = '', trial_context = NULL, user_id = NULL WHERE user_id = ?`, [userId],
        )).changes;
      }
      for (const row of await personSessions(tx, platform, userId)) {
        counts.sessions += (await tx.exec(
          `UPDATE sessions SET metadata = ${d.jsonRemoveParams("metadata", row.paths.length)} WHERE id = ?`,
          [...row.paths.map((path) => d.jsonPathParam(path)), row.id],
        )).changes;
      }
      counts.consult_intake_vouchers = (await tx.exec(
        `DELETE FROM consult_intake_vouchers WHERE platform = ? AND requester_id = ?`, [platform, userId],
      )).changes;
      const blocks = await eraseConsultBlocksForPerson(tx, platform, userId, hmacs ?? [], now);
      counts.consult_requester_blocks = blocks.changed;
      Object.assign(counts, await new OrgBudgetPersonalDataRepo(tx).eraseByHmacs(hmacs ?? []));
      await recordErasure(tx, "person_erase", platform, counts, now);
      return { counts, retained: blocks.retained, incomplete: hmacs === null ? [...HMAC_STORES] : [] };
    });
  }

  private requesterHmacs(platform: "discord" | "slack", userId: string): string[] | null {
    return this.options.requesterHmacs ? this.options.requesterHmacs(platform, userId) : null;
  }
}

/** 依頼者の生の ID を metadata に持つセッション。 ID は英数字だけと検証済みなので LIKE で先に絞る。 */
async function personSessions(db: DbQueryable, platform: "discord" | "slack", userId: string): Promise<Array<{ id: string; started_at: number; paths: string[] }>> {
  return (await db.query<{ id: string; started_at: number; metadata: string | null }>(
    `SELECT id, started_at, metadata FROM sessions WHERE metadata LIKE ? ORDER BY started_at`, [`%${userId}%`],
  ))
    .map((row) => ({ id: row.id, started_at: row.started_at, paths: sessionRequesterPaths(parseJson(row.metadata), platform, userId) }))
    .filter((row) => row.paths.length > 0);
}

async function eraseBountyReporter(tx: DbQueryable, platform: PersonPlatform, userId: string): Promise<number> {
  const reporters = await tx.query<{ id: string }>(`SELECT id FROM bounty_reporters WHERE platform = ? AND platform_user_id = ?`, [platform, userId]);
  for (const { id } of reporters) {
    // 報告そのもの (修正の記録) は残し、 その人が書いた原文と、 その人への参照を外す。
    await tx.exec(
      `UPDATE bounty_reports SET what_happened = '', repro_steps = '', intake_ref_json = '{}', reporter_id = NULL
        WHERE reporter_id = ?`,
      [id],
    );
    await tx.exec(`UPDATE bounty_reports SET recipient_reporter_id = NULL WHERE recipient_reporter_id = ?`, [id]);
    await tx.exec(`DELETE FROM bounty_reporters WHERE id = ?`, [id]);
  }
  return reporters.length;
}

async function personSessionMessages(db: DbQueryable, platform: PersonPlatform, userId: string): Promise<Array<{ id: number }>> {
  return (await db.query<{ id: number; metadata: string | null }>(
    `SELECT id, metadata FROM session_messages WHERE author_platform = ? AND metadata LIKE ?`,
    [platform, `%"inject_source":"${platform}:${userId}%`],
  ))
    .filter((row) => sourceIsPerson(parseJson(row.metadata)?.inject_source, platform, userId))
    .map(({ id }) => ({ id }));
}

async function personInjectEvents(db: DbQueryable, platform: PersonPlatform, userId: string): Promise<Array<{ id: number }>> {
  return (await db.query<{ id: number; payload: string }>(
    `SELECT id, payload FROM session_events WHERE kind = 'inject' AND payload LIKE ?`, [`%"source":"${platform}:${userId}%`],
  ))
    .filter((row) => sourceIsPerson(parseJson(row.payload)?.source, platform, userId))
    .map(({ id }) => ({ id }));
}

async function redactSessionMessages(
  tx: DbQueryable, ids: readonly number[], reason: string, now: number, options: { erasePerson?: boolean } = {},
): Promise<number> {
  // 人単位の削除では発言者名と inject_source (platform のユーザー ID・メッセージ ID) も落とす。
  const d = dialectOf(tx);
  const metadata = options.erasePerson ? markRedacted(d, "metadata", SESSION_MESSAGE_ID_PATHS) : markRedacted(d, "metadata");
  const sql = `UPDATE session_messages
        SET content = '', embeds = NULL, attachments = NULL,
            author_label = CASE WHEN CAST(? AS INTEGER) = 1 THEN '' ELSE author_label END,
            metadata = ${metadata}
      WHERE id = ?`;
  let changed = 0;
  for (const id of ids) changed += (await tx.exec(sql, [options.erasePerson ? 1 : 0, reason, now, id])).changes;
  return changed;
}

async function redactInjectEvents(
  tx: DbQueryable, ids: readonly number[], reason: string, now: number, options: { erasePerson?: boolean } = {},
): Promise<number> {
  // 人単位の削除では source に入った platform ID も落とす (発言単位の削除では誰の発言かの参照は残す)。
  const d = dialectOf(tx);
  const payload = `CASE WHEN ${d.jsonValid("payload")} THEN payload ELSE '{}' END`;
  const sql = `UPDATE session_events
        SET payload = ${d.jsonSet(payload, [
          { path: "$.text", value: "''", type: "text" },
          { path: "$.source", value: `CASE WHEN CAST(? AS INTEGER) = 1 THEN 'redacted' ELSE ${d.jsonText("payload", "$.source")} END`, type: "text" },
          { path: "$.redacted", value: `COALESCE(${d.jsonText("payload", "$.redacted")}, ?)`, type: "text" },
          { path: "$.redacted_at", value: `COALESCE(${d.jsonNumber("payload", "$.redacted_at")}, ?)`, type: "bigint" },
        ])}
      WHERE id = ?`;
  let changed = 0;
  for (const id of ids) changed += (await tx.exec(sql, [options.erasePerson ? 1 : 0, reason, now, id])).changes;
  return changed;
}

/** 消去の実行記録。 種別・platform・件数だけを残し、 本文と platform のユーザー ID は持たない。 */
async function recordErasure(
  tx: DbQueryable, kind: "person_erase" | "message_delete", platform: PersonPlatform, counts: object, now: number,
): Promise<void> {
  await tx.exec(`INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES (?, ?, ?, ?)`,
    [kind, platform, JSON.stringify(counts), now]);
}
