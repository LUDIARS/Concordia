/**
 * 連合リンク wire protocol v1 (本社 ⇄ 拠点)。
 *
 * ConcordiaEvent (プロセス内 event bus) とは独立した連合専用スキーマ。
 * spec/plan/multi-site-federation.md 未決事項の推奨どおり、拠点間互換は
 * このプロトコルの `v` だけで管理する (内部イベント形式の変更が拠点間の
 * 破壊的変更に直結しないようにする)。
 *
 * フレーム:
 *   site → hq : hello { site_id, token, site_version? }
 *   hq → site : welcome { hq_version, pending_events }
 *   hq → site : event { seq, payload }   (payload は不透明 JSON。中身は Phase 2+)
 *   hq → site : config-snapshot { snapshot } (link 確立直後の設定正本)
 *   hq → site : config-update { snapshot }   (明示再配布された設定正本)
 *   site → hq : ack { seq }              (seq 以下を受領済みとして outbox から削除)
 *   hq → site : error { code, message }  (close 直前の理由通知)
 *   双方向    : inquiry-request / inquiry-result (拠点間ワンショット調査、本社が中継)
 *   site → hq : activity-report { date_iso, deliveries } (本社が配送したタスクの記録、応答なし)
 *   site → hq : task-claim { request_id, capacity, capabilities } (配るタスクを求める。 SPEC-FED-TASK-ASSIGN)
 *   hq → site : task-assign { request_id, assignments }  (貸出。 組織キーで動かすタスクだけ)
 *   site → hq : task-heartbeat { assignment_ids }        (作業中の貸出の延長を求める)
 *   hq → site : task-lease { leases }                    (延長の結果。 null は打ち切り)
 *   site → hq : task-verdict / task-result               (精査の結果 / 作業の結果)
 *   hq → site : task-result-ack { assignment_id, accepted } (受け付けたか)
 *   (廃止) usage-report: 旧拠点が送る個人契約の週間使用量。 本社は本文を読まずに捨てる (RETIRED_FRAME_TYPES)
 *
 * 死活は WS プロトコルレベルの ping/pong (ws ライブラリ) で行い、
 * アプリフレームには持ち込まない。
 */

import { z } from "zod";
import { federationActorSchema, siteOwnerIdsSchema, type FederationActor } from "./site-actor.js";
import {
  RUNNER_KINDS,
  TASK_CONTRACTS,
  TASK_DATA_CLASSES,
  TASK_OUTCOMES,
  TASK_STAGES,
  TASK_VERDICTS,
  type RunnerKind,
  type TaskContract,
  type TaskDataClass,
  type TaskOutcome,
  type TaskStage,
  type TaskVerdict,
} from "./task-assignment-policy.js";

export const FEDERATION_PROTOCOL_VERSION = 1;

/** 拠点 ID: DNS ラベル風 (小文字英数 + ハイフン、先頭は英数、2〜64 文字)。 */
export const SITE_ID_PATTERN = /^[a-z0-9][a-z0-9-]{1,63}$/;

const versionField = z.literal(FEDERATION_PROTOCOL_VERSION);

const helloSchema = z.object({
  v: versionField,
  type: z.literal("hello"),
  site_id: z.string().regex(SITE_ID_PATTERN),
  token: z.string().min(1).max(512),
  site_version: z.string().max(100).optional(),
  platform: z.enum(["win32", "darwin"]).optional(),
  /**
   * 拠点の持ち主の写し (SPEC-FED-OWNER-CHECK)。 本社は拠点への起動・注入・回答の前に、 操作した人がこの中に
   * いるかを照合する。 古い拠点は送らない (本社はその拠点へ AI 実行系の指令を渡さない)。 古い本社は読み捨てる。
   */
  owner_ids: siteOwnerIdsSchema.optional(),
}).passthrough();

const welcomeSchema = z.object({
  v: versionField,
  type: z.literal("welcome"),
  hq_version: z.string().max(100),
  pending_events: z.number().int().nonnegative(),
}).passthrough();

const eventSchema = z.object({
  v: versionField,
  type: z.literal("event"),
  seq: z.number().int().positive(),
  payload: z.unknown(),
}).passthrough();

const ingressSchema = z.object({
  v: versionField,
  type: z.literal("ingress"),
  guild_id: z.string().min(1).max(100),
  channel_id: z.string().min(1).max(100),
  message_id: z.string().min(1).max(100),
  author_id: z.string().min(1).max(100),
  author_label: z.string().min(1).max(200),
  text: z.string().min(1).max(8_000),
  ts: z.number().int().nonnegative(),
  /** 発言元スレッドに付いた forum タグ名 (拠点タグの解決は本社側で済んでいる)。 */
  applied_tag_names: z.array(z.string().min(1).max(100)).max(20).optional(),
}).passthrough();

/**
 * 拠点セッションの質問カード (SPEC-FED-SITE-FORUM-PARITY)。 本社はボタン / 選択メニューにして出し、
 * 押された回答を ingress の `answer` で拠点へ返す。
 */
export const egressQuestionSchema = z.object({
  question_id: z.number().int().positive(),
  prompt: z.string().min(1).max(2_000),
  options: z.array(z.object({
    label: z.string().min(1).max(100),
    description: z.string().max(100).optional(),
  })).max(25),
  multi_select: z.boolean().optional(),
});
export type FederationEgressQuestion = z.infer<typeof egressQuestionSchema>;

const egressRequestSchema = z.object({
  v: versionField,
  type: z.literal("egress-request"),
  request_id: z.string().min(1).max(100),
  guild_id: z.string().min(1).max(100),
  channel_id: z.string().min(1).max(100),
  text: z.string().min(1).max(8_000),
  /**
   * 通常セッションと同じ見た目で出すための webhook 名・アイコン (SPEC-FED-SITE-FORUM-PARITY)。
   * 古い本社は読み捨て、 従来どおり "Concordia" で出す。
   */
  username: z.string().min(1).max(80).optional(),
  avatar_url: z.string().url().max(500).optional(),
  /** 起動した人へのメンションを求める。 誰をメンションするかは本社が自分の台帳で決める (拠点は ID を渡さない)。 */
  mention_requester: z.boolean().optional(),
  question: egressQuestionSchema.optional(),
  /**
   * 本社で書かれた返信を拠点のセッションが読み込んだ印 (通常セッションの inject ✅ と同じ)。
   * 指定があれば本社は text を投稿せず、 この本社メッセージに ✅ を付ける。
   * 古い本社は読み捨てて text ("✅") を投稿する。
   */
  ack_message_id: z.string().regex(/^\d{17,20}$/).optional(),
}).passthrough();

const egressResultSchema = z.object({
  v: versionField,
  type: z.literal("egress-result"),
  request_id: z.string().min(1).max(100),
  ok: z.boolean(),
  error: z.string().max(500).optional(),
}).passthrough();

/**
 * 拠点で起動したセッションを本社の Session フォーラムへ映す (SPEC-FED-SITE-SESSION-MIRROR)。
 * 拠点 → 本社で投稿を立てる依頼、 本社 → 拠点で立てた投稿の宛先を返す。
 */
const mirrorOpenRequestSchema = z.object({
  v: versionField,
  type: z.literal("mirror-open-request"),
  request_id: z.string().min(1).max(100),
  session_id: z.string().min(1).max(200),
  title: z.string().min(1).max(100),
  text: z.string().min(1).max(2_000),
}).passthrough();

const mirrorOpenResultSchema = z.object({
  v: versionField,
  type: z.literal("mirror-open-result"),
  request_id: z.string().min(1).max(100),
  ok: z.boolean(),
  guild_id: z.string().min(1).max(100).optional(),
  channel_id: z.string().min(1).max(100).optional(),
  error: z.string().max(500).optional(),
}).passthrough();

/**
 * 本社が配送したタスクの記録 (SPEC-FED-SITE-ACTIVITY、 設計 v0.4 §6「Worker から本社へ送る項目」)。
 * 拠点 → 本社の一方向。 同じ拠点・日付は後着で上書きするので応答は返さず、 拠点は定期的に送り直す。
 *
 * 送るのは表の「Cc が配送した指令の ID・状態・開始と終了の時刻・結果の参照」の行だけ。 拠点の持ち主が自分で
 * 始めたセッションは載せない。 題名・リポジトリ・ブランチ・provider・PR の題名は表に無いので送らない。
 * 旧版の形 (`sessions`) は新しい本社では受け付けず (invalid_frame として読み捨て)、 新しい形は古い本社で
 * 受け付けられない (同じく読み捨て)。 どちらも連合リンクは切れない。
 */
export const ACTIVITY_REPORT_MAX_DELIVERIES = 80;
/** 1 件に載せる結果の参照の上限と、 1 報告全体の上限。 */
export const ACTIVITY_DELIVERY_MAX_RESULTS = 5;
export const ACTIVITY_REPORT_MAX_RESULTS = 120;
/**
 * 1 報告の直列化後の上限 (UTF-8 バイト)。 本社の受信上限 (hq-listener の 64KB、 超えると接続ごと落ちる) より
 * 狭く取り、 拠点は超える分を古い記録から落として送る。
 */
export const ACTIVITY_REPORT_MAX_BYTES = 48 * 1024;
/**
 * 結果の参照。 GitHub の PR・Issue・コミットの URL (`url`) か、 拠点に置いた成果物の ID (`site-artifact`。
 * Revisor の local PR は `local-pr:<番号>`)。 成果物の本体・本文・差分・題名は送らない。
 */
/** 結果の参照として通す URL の形 (`https://github.com/<owner>/<repo>/(pull|issues|commit)/<id>`)。 */
export const ACTIVITY_RESULT_URL = /^https:\/\/github\.com\/[A-Za-z0-9_.-]{1,100}\/[A-Za-z0-9_.-]{1,100}\/(?:pull|issues|commit)\/[A-Za-z0-9]{1,64}$/;
/** 配送したタスクの状態 (セッションの状態と同じ値)。 */
export const ACTIVITY_DELIVERY_STATUSES = ["active", "blocked", "ended", "lost", "abandoned"] as const;
export const activityResultSchema = z.union([
  // GitHub の PR・issue・commit の URL だけ。 利用者情報・クエリ・フラグメントは持たない (拠点が正規化して送る)。
  z.object({ kind: z.literal("url"), url: z.string().max(300).regex(ACTIVITY_RESULT_URL) }).strict(),
  z.object({ kind: z.literal("site-artifact"), id: z.string().regex(/^[A-Za-z0-9][A-Za-z0-9:._-]{0,99}$/) }).strict(),
]);
export type FederationActivityResult = z.infer<typeof activityResultSchema>;
export const activityDeliverySchema = z.object({
  /** 指令の ID = 本社が拠点へ起動を渡したスレッドの ID (本社が自分の台帳で照合する)。 */
  delivery_id: z.string().regex(/^\d{5,32}$/),
  status: z.enum(ACTIVITY_DELIVERY_STATUSES),
  started_at: z.number().int().nonnegative(),
  ended_at: z.number().int().nonnegative().nullable(),
  results: z.array(activityResultSchema).max(ACTIVITY_DELIVERY_MAX_RESULTS).optional(),
}).strict();
export type FederationActivityDelivery = z.infer<typeof activityDeliverySchema>;

const activityReportSchema = z.object({
  v: versionField,
  type: z.literal("activity-report"),
  date_iso: z.string().regex(/^\d{4}-\d{2}-\d{2}$/),
  generated_at: z.number().int().nonnegative(),
  /** その日に配送されたタスクの総数 (deliveries が上限で切られていても総数は分かる)。 */
  delivery_count: z.number().int().nonnegative(),
  deliveries: z.array(activityDeliverySchema).max(ACTIVITY_REPORT_MAX_DELIVERIES),
}).passthrough().refine(
  (frame) => frame.deliveries.reduce((total, d) => total + (d.results?.length ?? 0), 0) <= ACTIVITY_REPORT_MAX_RESULTS,
  { message: `activity-report carries more than ${ACTIVITY_REPORT_MAX_RESULTS} results`, path: ["deliveries"] },
);

/**
 * 廃止したフレーム (2026-12-06、 別アカウント方針レビュー C2)。
 * 旧 `usage-report` は拠点の個人契約のプラン名・週間使用率・リセット時刻・7 日トークンを本社へ運んでいた。
 * 個人契約の値は端末の外に出さないので、 拠点は送らず、 本社は古い拠点から届いても捨てる。
 * 受信スキーマは v / type 以外を落とす (zod の strip) ので、 本文の値は検証結果・保存・ログのどこにも渡らない。
 * 未知フレームとして拒否すると 15 分ごとに警告ログが出るため、 既知の廃止フレームとして黙って捨てる。
 */
export const RETIRED_FRAME_TYPES = ["usage-report"] as const;
const retiredUsageReportSchema = z.object({
  v: versionField,
  type: z.literal("usage-report"),
}).strip();

/**
 * 拠点間ワンショット調査 (SPEC-FED-INQUIRY)。 本社 ⇄ 拠点の双方向。 拠点同士は本社が中継する。
 * target / origin は site_id か本社を表す "hq"。
 */
export const INQUIRY_HQ = "hq";
export const INQUIRY_MAX_PROMPT = 8_000;
export const INQUIRY_MAX_OUTPUT = 64_000;
export const INQUIRY_MIN_TIMEOUT_SEC = 30;
export const INQUIRY_MAX_TIMEOUT_SEC = 600;
const inquiryParty = z.union([z.literal(INQUIRY_HQ), z.string().regex(SITE_ID_PATTERN)]);

const inquiryRequestSchema = z.object({
  v: versionField,
  type: z.literal("inquiry-request"),
  request_id: z.string().min(1).max(100),
  origin: inquiryParty,
  target: inquiryParty,
  prompt: z.string().min(1).max(INQUIRY_MAX_PROMPT),
  project: z.string().regex(/^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/).optional(),
  timeout_sec: z.number().int().min(INQUIRY_MIN_TIMEOUT_SEC).max(INQUIRY_MAX_TIMEOUT_SEC),
  /**
   * 調査を操作した人 (Discord で確かめた人)。 実行側は自分の持ち主と照合し、 無ければ実行しない。
   * AI セッション・API 発の依頼は載せない (載せられない) ので、 実行されない (SPEC-FED-INQUIRY)。
   */
  actor: federationActorSchema.optional(),
}).passthrough();

const inquiryResultSchema = z.object({
  v: versionField,
  type: z.literal("inquiry-result"),
  request_id: z.string().min(1).max(100),
  ok: z.boolean(),
  output: z.string().max(INQUIRY_MAX_OUTPUT).optional(),
  error: z.string().max(500).optional(),
  executed_by: inquiryParty,
  duration_ms: z.number().int().nonnegative().optional(),
}).passthrough();

const configSnapshotSchema = z.object({
  discord: z.record(z.string()),
  templates: z.array(z.object({
    id: z.string(),
    call_name: z.string(),
    title: z.string(),
    target_provider: z.string(),
    model: z.string().nullable(),
  }).strict()),
  /**
   * 本社の社員名簿のうち役職を持つ人 (管理職以上) (SPEC-FED-STAFF-ROLES)。 拠点は自分の名簿と比べて
   * 高いほうの役職で権限を判定する。 名前やメモは渡さない (ID と役職だけ)。 古い本社は送らない。
   */
  staff_roles: z.array(z.object({
    platform: z.enum(["discord", "slack"]),
    user_id: z.string().min(1).max(100),
    role: z.enum(["manager", "executive"]),
  }).strict()).max(1_000).optional(),
}).strict();

const configSnapshotFrameSchema = z.object({
  v: versionField,
  type: z.literal("config-snapshot"),
  snapshot: configSnapshotSchema,
}).passthrough();

const configUpdateFrameSchema = z.object({
  v: versionField,
  type: z.literal("config-update"),
  snapshot: configSnapshotSchema,
}).passthrough();

const ackSchema = z.object({
  v: versionField,
  type: z.literal("ack"),
  seq: z.number().int().positive(),
}).passthrough();

export const FEDERATION_ERROR_CODES = [
  "auth_failed",
  "unsupported_version",
  "invalid_frame",
  "replaced",
  "revoked",
] as const;
export type FederationErrorCode = (typeof FEDERATION_ERROR_CODES)[number];

const errorSchema = z.object({
  v: versionField,
  type: z.literal("error"),
  code: z.enum(FEDERATION_ERROR_CODES),
  message: z.string().max(500),
}).passthrough();

// ---- タスクの配布 (SPEC-FED-TASK-ASSIGN) ----
// 管制は LLM を動かさず、 ランナーが精査と作業を行う。 配るのは組織キーで動かすタスクだけ。
// 本文 (brief) は管制が台帳に持つ依頼の写しで、 ランナー側でもデータ区分と未信頼の印で扱いを変える。

const taskIdField = z.string().min(1).max(100);
const assignmentIdField = z.string().min(1).max(100);
const taskRequestIdField = z.string().min(1).max(100);
const shortName = z.string().min(1).max(100);

const taskClaimSchema = z.object({
  v: versionField,
  type: z.literal("task-claim"),
  request_id: taskRequestIdField,
  /** 今すぐ引き受けられる件数。 0 は「今は要らない」(管制は貸出を空で返す)。 */
  capacity: z.number().int().min(0).max(32),
  capabilities: z.object({
    runner_kind: z.enum(RUNNER_KINDS),
    providers: z.array(shortName).max(20),
    projects: z.array(shortName).max(200),
    /** この管制の組織キーを持っているか。 キーそのものは送らない。 */
    contracts: z.array(z.enum(TASK_CONTRACTS)).max(TASK_CONTRACTS.length),
    data_class_max: z.enum(TASK_DATA_CLASSES),
  }).strict(),
}).passthrough();

const taskAssignmentSchema = z.object({
  assignment_id: assignmentIdField,
  task_id: taskIdField,
  lease_expires_at: z.number().int().nonnegative(),
  contract: z.enum(TASK_CONTRACTS),
  stage: z.enum(TASK_STAGES),
  project: shortName,
  provider: shortName,
  data_class: z.enum(TASK_DATA_CLASSES),
  untrusted_input: z.boolean(),
  brief: z.string().min(1).max(8_000),
}).strict();

const taskAssignSchema = z.object({
  v: versionField,
  type: z.literal("task-assign"),
  request_id: taskRequestIdField,
  assignments: z.array(taskAssignmentSchema).max(32),
}).passthrough();

const taskHeartbeatSchema = z.object({
  v: versionField,
  type: z.literal("task-heartbeat"),
  assignment_ids: z.array(assignmentIdField).min(1).max(32),
}).passthrough();

const taskLeaseSchema = z.object({
  v: versionField,
  type: z.literal("task-lease"),
  leases: z.array(z.object({
    assignment_id: assignmentIdField,
    /** null は打ち切り。 ランナーは作業を止め、 結果を送らない。 */
    lease_expires_at: z.number().int().nonnegative().nullable(),
  }).strict()).max(32),
}).passthrough();

const taskVerdictSchema = z.object({
  v: versionField,
  type: z.literal("task-verdict"),
  assignment_id: assignmentIdField,
  verdict: z.enum(TASK_VERDICTS),
  reason: z.string().max(2_000),
}).passthrough();

const taskUsageSchema = z.object({
  input_tokens: z.number().int().nonnegative(),
  output_tokens: z.number().int().nonnegative(),
}).strict();

const taskResultSchema = z.object({
  v: versionField,
  type: z.literal("task-result"),
  assignment_id: assignmentIdField,
  outcome: z.enum(TASK_OUTCOMES),
  summary: z.string().max(4_000),
  result_url: z.string().url().max(2_000).optional(),
  usage: taskUsageSchema.optional(),
}).passthrough();

const taskResultAckSchema = z.object({
  v: versionField,
  type: z.literal("task-result-ack"),
  assignment_id: assignmentIdField,
  accepted: z.boolean(),
  reason: z.enum(["duplicate", "not-holder", "expired", "unknown-assignment"]).optional(),
}).passthrough();

const frameSchemas = {
  hello: helloSchema,
  welcome: welcomeSchema,
  event: eventSchema,
  ingress: ingressSchema,
  "egress-request": egressRequestSchema,
  "egress-result": egressResultSchema,
  "config-snapshot": configSnapshotFrameSchema,
  "config-update": configUpdateFrameSchema,
  ack: ackSchema,
  error: errorSchema,
  "inquiry-request": inquiryRequestSchema,
  "inquiry-result": inquiryResultSchema,
  "mirror-open-request": mirrorOpenRequestSchema,
  "mirror-open-result": mirrorOpenResultSchema,
  "activity-report": activityReportSchema,
  "usage-report": retiredUsageReportSchema,
  "task-claim": taskClaimSchema,
  "task-assign": taskAssignSchema,
  "task-heartbeat": taskHeartbeatSchema,
  "task-lease": taskLeaseSchema,
  "task-verdict": taskVerdictSchema,
  "task-result": taskResultSchema,
  "task-result-ack": taskResultAckSchema,
} as const;

export type FederationHelloFrame = z.infer<typeof helloSchema>;
export type FederationWelcomeFrame = z.infer<typeof welcomeSchema>;
export type FederationEventFrame = z.infer<typeof eventSchema>;
export type FederationIngressFrame = z.infer<typeof ingressSchema>;
export type FederationEgressRequestFrame = z.infer<typeof egressRequestSchema>;
/** 本社が Discord へ渡す形。 メンション先は本社の台帳で決めた起動者だけ (拠点の申告は使わない)。 */
export type FederationEgressDelivery = FederationEgressRequestFrame & { mention_user_id?: string };
export type FederationEgressResultFrame = z.infer<typeof egressResultSchema>;
export type FederationConfigSnapshot = z.infer<typeof configSnapshotSchema>;
export type FederationConfigSnapshotFrame = z.infer<typeof configSnapshotFrameSchema>;
export type FederationConfigUpdateFrame = z.infer<typeof configUpdateFrameSchema>;
export type FederationAckFrame = z.infer<typeof ackSchema>;
export type FederationErrorFrame = z.infer<typeof errorSchema>;
export type FederationInquiryRequestFrame = z.infer<typeof inquiryRequestSchema>;
export type FederationInquiryResultFrame = z.infer<typeof inquiryResultSchema>;
export type FederationMirrorOpenRequestFrame = z.infer<typeof mirrorOpenRequestSchema>;
export type FederationMirrorOpenResultFrame = z.infer<typeof mirrorOpenResultSchema>;
export type FederationActivityReportFrame = z.infer<typeof activityReportSchema>;
/** 廃止フレーム。 v と type しか持たない (本文は parse で捨てる)。 */
export type FederationRetiredUsageReportFrame = z.infer<typeof retiredUsageReportSchema>;
export type FederationTaskClaimFrame = z.infer<typeof taskClaimSchema>;
export type FederationTaskAssignment = z.infer<typeof taskAssignmentSchema>;
export type FederationTaskAssignFrame = z.infer<typeof taskAssignSchema>;
export type FederationTaskHeartbeatFrame = z.infer<typeof taskHeartbeatSchema>;
export type FederationTaskLeaseFrame = z.infer<typeof taskLeaseSchema>;
export type FederationTaskVerdictFrame = z.infer<typeof taskVerdictSchema>;
export type FederationTaskResultFrame = z.infer<typeof taskResultSchema>;
export type FederationTaskResultAckFrame = z.infer<typeof taskResultAckSchema>;
export type FederationFrame =
  | FederationHelloFrame
  | FederationWelcomeFrame
  | FederationEventFrame
  | FederationIngressFrame
  | FederationEgressRequestFrame
  | FederationEgressResultFrame
  | FederationConfigSnapshotFrame
  | FederationConfigUpdateFrame
  | FederationAckFrame
  | FederationErrorFrame
  | FederationInquiryRequestFrame
  | FederationInquiryResultFrame
  | FederationMirrorOpenRequestFrame
  | FederationMirrorOpenResultFrame
  | FederationActivityReportFrame
  | FederationRetiredUsageReportFrame
  | FederationTaskClaimFrame
  | FederationTaskAssignFrame
  | FederationTaskHeartbeatFrame
  | FederationTaskLeaseFrame
  | FederationTaskVerdictFrame
  | FederationTaskResultFrame
  | FederationTaskResultAckFrame;

export type FederationFrameType = FederationFrame["type"];

export type ParseFederationFrameResult =
  | { ok: true; frame: FederationFrame }
  | { ok: false; reason: "invalid_frame" | "unsupported_version" | "unknown_type"; detail?: string };

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null && !Array.isArray(value);
}

/**
 * detail は拒否理由の監査ログに出る = 相手 (未認証でもよい) が長さを決められる。
 * ログを埋める手口を防ぐため、値そのものを出す箇所は必ずここを通して詰める。
 */
const MAX_DETAIL_LENGTH = 120;

function clampDetail(detail: string): string {
  return detail.length > MAX_DETAIL_LENGTH ? `${detail.slice(0, MAX_DETAIL_LENGTH)}…` : detail;
}

/** raw WS text → validated frame。連合面で受け付ける操作はここで列挙されたものだけ。 */
export function parseFederationFrame(raw: unknown): ParseFederationFrameResult {
  let input: unknown = raw;
  if (typeof raw === "string") {
    try {
      input = JSON.parse(raw);
    } catch {
      return { ok: false, reason: "invalid_frame", detail: "not JSON" };
    }
  }
  if (!isRecord(input) || typeof input.type !== "string") {
    return { ok: false, reason: "invalid_frame", detail: "missing string type" };
  }
  if (input.v !== FEDERATION_PROTOCOL_VERSION) {
    return { ok: false, reason: "unsupported_version", detail: clampDetail(`v=${String(input.v)}`) };
  }
  // Object.hasOwn 必須: 素の object literal なので `type:"constructor"` /
  // `"toString"` / `"__proto__"` だと Object.prototype 由来の値が truthy で返り、
  // 直後の safeParse が TypeError を投げて未認証の相手に例外を起こさせられる
  // (= 接続を閉じずレート制限にも記録されないまま error チャンネルを埋められる)。
  if (!Object.hasOwn(frameSchemas, input.type)) {
    return { ok: false, reason: "unknown_type", detail: clampDetail(input.type) };
  }
  const schema = frameSchemas[input.type as FederationFrameType];
  const parsed = schema.safeParse(input);
  if (!parsed.success) {
    return {
      ok: false,
      reason: "invalid_frame",
      detail: clampDetail(parsed.error.issues.map((issue) => issue.message).join("; ")),
    };
  }
  return { ok: true, frame: parsed.data as FederationFrame };
}

/**
 * 送信フレーム (v は serialize が付ける)。受信用の z.infer 型から Omit で導出しない:
 * `.passthrough()` が付ける index signature のせいで Omit が
 * `{[k: string]: unknown}` へ潰れ、任意の object が通ってしまうため
 * (union に対する Omit は共通キーしか残さないので二重に効かない)。
 * 送信側だけは明示的に列挙して、組み立てミスを型で捕まえる。
 */
export type FederationFrameInput =
  | { type: "hello"; site_id: string; token: string; site_version?: string; platform?: "win32" | "darwin"; owner_ids?: readonly FederationActor[] }
  | { type: "welcome"; hq_version: string; pending_events: number }
  | { type: "event"; seq: number; payload: unknown }
  | { type: "ingress"; guild_id: string; channel_id: string; message_id: string; author_id: string; author_label: string; text: string; ts: number; applied_tag_names?: readonly string[] }
  | { type: "egress-request"; request_id: string; guild_id: string; channel_id: string; text: string; username?: string; avatar_url?: string; mention_requester?: boolean; question?: FederationEgressQuestion; ack_message_id?: string }
  | { type: "egress-result"; request_id: string; ok: boolean; error?: string }
  | { type: "config-snapshot"; snapshot: FederationConfigSnapshot }
  | { type: "config-update"; snapshot: FederationConfigSnapshot }
  | { type: "ack"; seq: number }
  | { type: "error"; code: FederationErrorCode; message: string }
  | { type: "inquiry-request"; request_id: string; origin: string; target: string; prompt: string; project?: string; timeout_sec: number; actor?: FederationActor }
  | { type: "inquiry-result"; request_id: string; ok: boolean; output?: string; error?: string; executed_by: string; duration_ms?: number }
  | { type: "mirror-open-request"; request_id: string; session_id: string; title: string; text: string }
  | { type: "mirror-open-result"; request_id: string; ok: boolean; guild_id?: string; channel_id?: string; error?: string }
  | { type: "activity-report"; date_iso: string; generated_at: number; delivery_count: number; deliveries: readonly FederationActivityDelivery[] }
  | {
    type: "task-claim";
    request_id: string;
    capacity: number;
    capabilities: { runner_kind: RunnerKind; providers: readonly string[]; projects: readonly string[]; contracts: readonly TaskContract[]; data_class_max: TaskDataClass };
  }
  | {
    type: "task-assign";
    request_id: string;
    assignments: readonly {
      assignment_id: string; task_id: string; lease_expires_at: number; contract: TaskContract; stage: TaskStage;
      project: string; provider: string; data_class: TaskDataClass; untrusted_input: boolean; brief: string;
    }[];
  }
  | { type: "task-heartbeat"; assignment_ids: readonly string[] }
  | { type: "task-lease"; leases: readonly { assignment_id: string; lease_expires_at: number | null }[] }
  | { type: "task-verdict"; assignment_id: string; verdict: TaskVerdict; reason: string }
  | { type: "task-result"; assignment_id: string; outcome: TaskOutcome; summary: string; result_url?: string; usage?: { input_tokens: number; output_tokens: number } }
  | { type: "task-result-ack"; assignment_id: string; accepted: boolean; reason?: "duplicate" | "not-holder" | "expired" | "unknown-assignment" };

export function serializeFederationFrame(frame: FederationFrameInput): string {
  return JSON.stringify({ ...frame, v: FEDERATION_PROTOCOL_VERSION });
}
