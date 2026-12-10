/**
 * イベントバス (src/events.ts) の全種類の棚卸しと、 プロセスの外 (KVS の pub/sub) へ出す型
 * (spec/feature/kvs-signals.md の SPEC-CC-KVS-EVENT-INVENTORY)。
 *
 * - 種類ごとに「出す (許可した項目だけ)」か「出さない (理由)」を決める。 `Record<ConcordiaEvent["type"], …>` なので、
 *   events.ts に種類を足すと、 ここで決めるまで型の検査が通らない。
 * - 出すのは、 項目がすべて内部の ID・件数・状態・決まった語・時刻の種類だけ。 受けた側はその項目だけで元の形の
 *   イベントを作り直せる (どの項目も許可リストにある)。 本文・人の表示名・人の platform ID・パス・コマンドを持つ種類は出さない
 *   (`chat.posted` の `author_label`・`mention_user_ids` など。 移行の設計 §2.3)。
 * - 出すときも、 許可リストに無い項目 (後から型に足した項目など) があれば出さない (KVS には何も送らない)。
 *
 * SRP: 棚卸しの表と、 出す形への写し・受けた形の検査 (純関数) だけ。
 */
import type { ConcordiaEvent } from "../events.js";
import {
  checkFields,
  count,
  epoch,
  type FieldCheck,
  hexToken,
  internalId,
  KvsSchemaError,
  listOf,
  oneOf,
  orNull,
  rowId,
  word,
} from "./kvs-schema.js";

export type ConcordiaEventType = ConcordiaEvent["type"];

export interface RelayedEntry {
  readonly relay: true;
  /** 出す項目 (`type` を除く)。 */
  readonly fields: Readonly<Record<string, FieldCheck>>;
  readonly required: readonly string[];
  /** どのプロセスで出るか (棚卸しの記録)。 */
  readonly emittedBy: string;
}

export interface LocalOnlyEntry {
  readonly relay: false;
  /** 出さない理由 (どの項目が本文・人の ID・パスか)。 */
  readonly reason: string;
  readonly emittedBy: string;
}

export type InventoryEntry = RelayedEntry | LocalOnlyEntry;

const ts = epoch;
const sessionId = internalId;

function relayed(emittedBy: string, fields: Record<string, FieldCheck>, optional: readonly string[] = []): RelayedEntry {
  return Object.freeze({
    relay: true,
    fields: Object.freeze(fields),
    required: Object.freeze(Object.keys(fields).filter((name) => !optional.includes(name))),
    emittedBy,
  });
}

function localOnly(emittedBy: string, reason: string): LocalOnlyEntry {
  return Object.freeze({ relay: false, reason, emittedBy });
}

const DIRECTOR_STEP = oneOf(["pending", "active", "blocked", "completed", "cancelled"]);

/** 全種類の棚卸し。 */
export const EVENT_INVENTORY: Readonly<Record<ConcordiaEventType, InventoryEntry>> = Object.freeze({
  "consultation.safety_blocked": relayed("本体 (相談の情報保護の判定)", { audit_id: internalId, ts }),
  "org_budget.owner_notice": localOnly("本体 (予算のしきい値)", "text (持ち主へ送る文)"),
  "session.started": localOnly("本体 (登録)・chat-worker (取りこぼしの補い)", "repo_path (作業のパス)"),
  "session.lost": relayed("本体 (sweeper)", { session_id: sessionId, ts }),
  "session.ended": relayed("本体 (終了の流れ)", { session_id: sessionId, ts }),
  "session.event": relayed("本体 (API・taskflow・統計の見張り)", { session_id: sessionId, kind: word, ts }),
  "session.task_changed": localOnly("本体 (登録の更新)・実装の道具", "previous_task・current_task (作業の文)"),
  "chat.posted": localOnly("本体 (チャット・巡回・配備の記録ほか)", "author_label (人の表示名)・mention_user_ids (人の platform ID)・channel (チャンネルの名前)"),
  "task.enqueued": relayed("本体", { session_id: sessionId, task_id: rowId, kind: word, ts }),
  "operational.claim.opened": localOnly("本体 (テストの交通整備)", "resource・branch・note (作業の文)"),
  "operational.claim.released": localOnly("本体 (テストの交通整備)", "resource・branch・note (作業の文)"),
  "skill.snapshot": localOnly("本体 (skill の API)", "repo_path (作業のパス)・skill_name"),
  "report.generated": relayed("本体 (終了の流れ)", { session_id: sessionId, ts }),
  "rule.changed": relayed("本体 (規則・巡回の API)", {
    rule_id: orNull(internalId),
    action: oneOf(["add", "remove", "toggle", "fire", "skip", "error"]),
    ts,
  }),
  "delegation.templates_changed": relayed("本体 (委託のテンプレートの API)", {
    action: oneOf(["create", "import", "duplicate", "patch", "delete"]),
    template_id: orNull(internalId),
    call_name: orNull(word),
    ts,
  }),
  "delegation.mirror": localOnly("本体・workflow-worker (委託の見張り)", "text (委託の発言の写し)"),
  "delegation.run_changed": relayed("本体・workflow-worker (委託の run の状態)", {
    parent_session_id: orNull(sessionId),
    run_id: internalId,
    status: word,
    ts,
  }),
  "taskflow.user_decision": localOnly("本体 (taskflow)", "text (判断の文)・mention_user_id (人の platform ID)"),
  "taskflow.completion_detected": relayed("本体 (taskflow)", {
    session_id: sessionId,
    pr_number: orNull(count),
    outcome: word,
    decision_id: rowId,
    ts,
  }, ["decision_id"]),
  "taskflow.residual_checked": relayed("本体 (taskflow)", {
    session_id: sessionId,
    outcome: oneOf(["next-task", "decompose", "none"]),
    pending_count: count,
    ts,
  }),
  "taskflow.continue_requested": localOnly("本体 (taskflow)", "text (続ける指示の文)"),
  "director.plan_submitted": localOnly("本体 (Director の API)", "markdown (計画の本文)"),
  "director.step_changed": relayed("本体 (Director)", {
    case_id: internalId,
    step_id: internalId,
    status: DIRECTOR_STEP,
    previous_status: DIRECTOR_STEP,
    ts,
  }),
  "team.created": localOnly("本体 (チームの API)", "name・slug (チームの名前)"),
  "team.changed": relayed("本体 (チームの API・Discord のチームの管理)", {
    event_id: internalId,
    team_id: internalId,
    fields: listOf(word),
    ts,
  }),
  "department.changed": relayed("本体 (部署)", {
    event_id: internalId,
    department_id: internalId,
    subsidiary_id: orNull(internalId),
    action: oneOf(["created", "updated", "archived", "restored"]),
    fields: listOf(word),
    ts,
  }),
  "consultation.channel_restore_requested": relayed("本体 (相談の API)", {
    event_id: internalId,
    consultation_id: internalId,
    subsidiary_id: orNull(internalId),
    mode: oneOf(["rebuild", "repost", "finish"]),
    ts,
  }),
  "consultation.proposed": localOnly("本体 (相談の API)", "channel_id (Discord のチャンネルの platform ID)"),
  "discord.private_channel.requested": relayed("本体 (報告用チャンネルの API)", { event_id: internalId, private_channel_id: internalId, ts }),
  "discord.test_forum.purge_closed_requested": relayed("本体 (Test フォーラムの管理)", {
    event_id: internalId,
    subsidiary_id: orNull(internalId),
    ts,
  }),
  "staff.access_changed": relayed("本体 (社員名簿・privacy の API)", { platform: oneOf(["discord", "slack"]), ts }),
  "team.card_requested": localOnly("本体 (チームのカード・Director の巡回)", "title・body (カードの本文)"),
  "inquiry.resolved": localOnly("本体 (問い合わせの API)", "supervisor_user_id (人の platform ID)・category"),
  "process.started": localOnly("本体 (プロセスの起動)", "cwd・command (パスとコマンド)"),
  "process.log": localOnly("本体 (プロセスの起動)", "line (出力の本文)"),
  "process.exited": localOnly("本体 (プロセスの起動)", "process_name (コマンドの名前)"),
  "stat.collected": relayed("本体 (統計の API)", { session_id: sessionId, stat_id: rowId, ts }),
  "pr.changed": relayed("本体 (PR の取り込み・照合)", { reason: oneOf(["ingest", "reconcile", "full-sync"]), ts }),
  "error.reported": localOnly("各プロセス (エラーの報告)", "message・detail (誤りの文。 本文や値を含みうる)"),
  "session.inject": localOnly("本体・各 Bot・委託ほか", "text (指示の本文)・author_label (人の表示名)"),
  "session.stall_nudged": relayed("本体 (停滞の確認)", { target_session_id: sessionId, idle_sec: count, ts }),
  "session.human_todos_changed": localOnly("本体 (人のやることの巡回)", "text (報告の本文)"),
  "transcript.frame": localOnly("本体・Discord の Bot", "payload (transcript の中身)"),
  "session.permission_request": localOnly("本体 (権限の確認)", "tool_input (道具の入力)・requester_user_id (人の platform ID)"),
  "question.posted": localOnly("本体 (質問の橋渡し)", "question・options (質問の本文)・requester_user_id (人の platform ID)"),
  "question.answered": localOnly("本体 (回答)", "answer_text (回答の本文)・answerer (人の platform ID)"),
  "question.resolved": relayed("本体 (質問の失効)", { target_session_id: sessionId, question_id: rowId, ts }),
  "session.message": localOnly("本体 (発言の層)", "message (発言の行そのもの)"),
  "session.message.summary": relayed("本体 (発言の層)", { target_session_id: sessionId, latest_id: rowId, ts }),
  "federation.site.connected": relayed("本体 (本社の連合の受け口)", { site_id: internalId, ts }),
  "federation.site.disconnected": relayed("本体 (本社の連合の受け口)", { site_id: internalId, ts }),
  "ping": localOnly("本体 (WS の生存確認)", "プロセスの中の生存確認で、 外へ出す意味が無い"),
});

/** 出す種類の名前。 */
export function relayedEventTypes(): ConcordiaEventType[] {
  return (Object.keys(EVENT_INVENTORY) as ConcordiaEventType[]).filter((type) => EVENT_INVENTORY[type].relay);
}

/** 中継のメッセージ (KVS へ出す型)。 */
export interface RelayedEventMessage {
  /** 出したプロセスの印。 */
  readonly origin: string;
  readonly event: { readonly type: ConcordiaEventType } & Readonly<Record<string, unknown>>;
}

function entryOf(type: unknown): RelayedEntry | null {
  if (typeof type !== "string" || !Object.hasOwn(EVENT_INVENTORY, type)) return null;
  const entry = EVENT_INVENTORY[type as ConcordiaEventType];
  return entry.relay ? entry : null;
}

/**
 * イベントを出す形にする。 出さない種類なら null。 出す種類で許可リストに合わない項目があれば KvsSchemaError
 * (中身の値は文に入れない)。
 */
export function toRelayedMessage(event: ConcordiaEvent, origin: string): RelayedEventMessage | null {
  const entry = entryOf(event.type);
  if (!entry) return null;
  if (!hexToken(origin)) throw new KvsSchemaError("The event relay needs a process origin token.");
  const { type, ...fields } = event as { type: ConcordiaEventType } & Record<string, unknown>;
  // undefined の任意項目は持たないものとして扱う (JSON にしても残らない)。
  const defined = Object.fromEntries(Object.entries(fields).filter(([, value]) => value !== undefined));
  checkFields(`KVS event '${type}'`, entry.fields, defined, entry.required);
  return { origin, event: { type, ...defined } };
}

/**
 * 受けたメッセージを確かめて、 元の形のイベントに戻す。 合わなければ null (捨てる)。
 * 出す種類のイベントは許可した項目だけで成り立つので、 確かめた項目をそのまま元の形とする。
 */
export function parseRelayedMessage(raw: string): { origin: string; event: ConcordiaEvent } | null {
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return null;
    const { origin, event } = parsed as { origin?: unknown; event?: unknown };
    if (!hexToken(origin) || !event || typeof event !== "object" || Array.isArray(event)) return null;
    const { type, ...fields } = event as Record<string, unknown>;
    const entry = entryOf(type);
    if (!entry) return null;
    checkFields(`KVS event '${String(type)}'`, entry.fields, fields, entry.required);
    return { origin: origin as string, event: { type, ...fields } as ConcordiaEvent };
  } catch {
    return null;
  }
}

