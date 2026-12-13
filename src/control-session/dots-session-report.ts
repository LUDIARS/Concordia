/**
 * dots へのアクティブなセッションの定期報告 (純関数)。
 * 報告の要否・重複判定キー・params の中身を決める。中身は DUET.md「Duet セッション受け口の設計案」の
 * 観測の項目 (schemaVersion・eventId・source・provider・environment・nativeSessionId・observedAt・revision・state・lictor
 * と任意の projectKey / taskKeys / ccSessionId) と取込単位 (snapshotId・complete・件数) だけで、8000 バイト以内に収める。
 * 2026-12-13 neco の判断「項目を設計に合わせる」。受信 API の開通までは指令ブリッジで届ける。
 * 登録・前回の報告の後始末・状態の保存は dots-session-report-dispatch.ts が行う。
 *
 * 2026-12-13 neco 指示「dotsにアクティブなセッション情報の定期報告を入れる」。
 * 管制チャンネルの毎時まとめ (§7) は Discord への進捗の配達停止 (discord-progress-status-silence.md) で
 * 投稿されなくなったので、同じ材料を指令ブリッジで dots へ届ける。
 *
 * @implements spec/feature/control-session.md §14 dots への定期報告 (CC-CTL-INV-11 / CC-CTL-INV-12)
 */
import { SESSION_STATUS_ORDER, type SessionActivityStatus } from "../control/session-classify.js";
import type { SessionWithProgress } from "./session-progress-view.js";

export const DOTS_REPORT_DEFAULT_INTERVAL_MINUTES = 60;
export const DOTS_REPORT_MIN_INTERVAL_MINUTES = 10;
export const DOTS_REPORT_MAX_INTERVAL_MINUTES = 1440;
/** 重複判定キーの接頭辞。受け取られていない前回の報告を探すのにも使う。 */
export const DOTS_REPORT_DEDUPE_PREFIX = "control-report:";
/** 実行時の内部状態 (設定ではない)。設定レジストリの名前空間 (admin. / harness.) の外に置く。 */
export const DOTS_REPORT_STATE_KEY = "control_session.dots_report_state";
/** 指令ブリッジの params の上限 (CC-INST-INV-01) に余白を残す。 */
export const DOTS_REPORT_PARAMS_MAX_BYTES = 7800;

const MAX_TASK_KEYS = 3;
const JST_OFFSET_MS = 9 * 60 * 60 * 1000;

export interface DotsReportState {
  instruction_id: string | null;
  registered_at: number | null;
}

export type DotsReportDecision =
  | { kind: "skip"; reason: "disabled" | "not_due" }
  | { kind: "register"; dedupeKey: string };

/** DUET.md「Duet セッション受け口の設計案」の state。 */
export type ObservedState = "active" | "idle" | "waiting" | "ended" | "archived" | "unknown";
export type ObservedEnvironment = "pc" | "cloud" | "unknown";

/**
 * 1 セッションの観測 (DUET.md の必須項目 + 任意項目の projectKey / taskKeys / ccSessionId)。
 * 会話本文・ホスト名・秘密・承認カード・自由記述・URL は持たない。
 */
export interface SessionObservation {
  schemaVersion: 1;
  eventId: string;
  source: "cc";
  provider: string;
  environment: ObservedEnvironment;
  nativeSessionId: string;
  observedAt: string;
  revision: number;
  state: ObservedState;
  /** Cc は Lictor の接続を確かめていないので常に unknown (推測しない)。 */
  lictor: "unknown";
  ccSessionId: string;
  projectKey?: string;
  taskKeys?: string[];
}

export interface DotsReportParams {
  [key: string]: unknown;
  kind: "session_observations";
  schemaVersion: 1;
  dedupe_key: string;
  snapshot: {
    snapshotId: string;
    source: "cc";
    /** 一覧を落とさず全件載せたときだけ true。 */
    complete: boolean;
    count: number;
    total: number;
    observedAt: string;
  };
  counts: Record<ObservedState, number>;
  observations: SessionObservation[];
  /** 上限に収めるため末尾から落とした件数。 */
  truncated: number;
}

/** 保存値を読む。壊れていれば未登録として扱う。 */
export function readDotsReportState(raw: string | null): DotsReportState {
  try {
    const value = JSON.parse(raw ?? "null") as Partial<DotsReportState> | null;
    return {
      instruction_id: typeof value?.instruction_id === "string" ? value.instruction_id : null,
      registered_at: typeof value?.registered_at === "number" ? value.registered_at : null,
    };
  } catch {
    return { instruction_id: null, registered_at: null };
  }
}

/** 範囲外・数でない値は既定の 60 分。 */
export function normalizeReportInterval(minutes: number | null | undefined): number {
  if (typeof minutes !== "number" || !Number.isInteger(minutes)) return DOTS_REPORT_DEFAULT_INTERVAL_MINUTES;
  if (minutes < DOTS_REPORT_MIN_INTERVAL_MINUTES || minutes > DOTS_REPORT_MAX_INTERVAL_MINUTES) return DOTS_REPORT_DEFAULT_INTERVAL_MINUTES;
  return minutes;
}

/** 間隔の区切り (JST の分) を重複判定キーにする。同じ区切りでは 2 件目を積まない。 */
export function reportDedupeKey(nowMs: number, intervalMinutes: number): string {
  const intervalMs = intervalMinutes * 60_000;
  const bucket = Math.floor((nowMs + JST_OFFSET_MS) / intervalMs) * intervalMs;
  const d = new Date(bucket);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${DOTS_REPORT_DEDUPE_PREFIX}${d.getUTCFullYear()}-${pad(d.getUTCMonth() + 1)}-${pad(d.getUTCDate())}T${pad(d.getUTCHours())}:${pad(d.getUTCMinutes())}+09:00`;
}

/** 無効なら積まない。前回から間隔が経っていない (時計が戻ったときは経ったとみなす) なら積まない。 */
export function decideDotsReport(input: {
  enabled: boolean;
  state: DotsReportState;
  nowMs: number;
  intervalMinutes: number;
}): DotsReportDecision {
  if (!input.enabled) return { kind: "skip", reason: "disabled" };
  const last = input.state.registered_at;
  if (last !== null && input.nowMs >= last && input.nowMs - last < input.intervalMinutes * 60_000) {
    return { kind: "skip", reason: "not_due" };
  }
  return { kind: "register", dedupeKey: reportDedupeKey(input.nowMs, input.intervalMinutes) };
}

const SCHEMA_VERSION = 1 as const;
/** Lictor が起動する CLI のセッションは本社PCで動く。Cc が API を直接呼ぶ相談などは場所を決めない。 */
const PC_PROVIDERS = new Set(["claude-code", "gemini-cli", "antigravity-cli", "grok-cli", "codex-cli", "codex-sdk", "local-llm"]);

/** Cc の分類を DUET.md の state に写す。未分類は unknown。 */
export function toObservedState(status: SessionActivityStatus | null): ObservedState {
  switch (status) {
    case "working": return "active";
    case "human_wait":
    case "awaiting_result": return "waiting";
    case "end_candidate":
    case "stalled":
    case "unresponsive": return "idle";
    default: return "unknown";
  }
}

function statusRank(status: SessionActivityStatus | null): number {
  if (status === null) return SESSION_STATUS_ORDER.length;
  return SESSION_STATUS_ORDER.indexOf(status);
}

function isoSeconds(ms: number): string {
  return new Date(ms).toISOString().replace(/\.\d{3}Z$/, "Z");
}

/** 1 セッションの観測。revision は行の更新と分類の新しいほう (秒)。同じ revision なら eventId も同じになり、再送は重複として捨てられる。 */
export function toObservation(row: SessionWithProgress, provider: string | undefined, nowMs: number): SessionObservation {
  const revision = Math.max(row.updated_at, row.classified_at ?? 0);
  const observation: SessionObservation = {
    schemaVersion: SCHEMA_VERSION,
    eventId: `cc:${row.session_id}:${revision}`,
    source: "cc",
    provider: provider ?? "unknown",
    environment: provider && PC_PROVIDERS.has(provider) ? "pc" : "unknown",
    nativeSessionId: row.session_id,
    observedAt: isoSeconds(nowMs),
    revision,
    state: toObservedState(row.status),
    lictor: "unknown",
    ccSessionId: row.session_id,
  };
  if (row.project) observation.projectKey = row.project;
  if (row.progress.tasks.state === "ok" && row.progress.tasks.items.length > 0) {
    observation.taskKeys = row.progress.tasks.items.slice(0, MAX_TASK_KEYS).map((item) => item.reference);
  }
  return observation;
}

function byteLength(value: unknown): number {
  return Buffer.byteLength(JSON.stringify(value), "utf8");
}

/** 人の手当てが要る順 (停止 → 応答なし → 人間の判断待ち → … → 作業中 → 未分類)、同じ分類では無活動の長い順。 */
function sortRows(rows: readonly SessionWithProgress[]): SessionWithProgress[] {
  return [...rows].sort((a, b) => statusRank(a.status) - statusRank(b.status)
    || (a.last_activity_at ?? Number.MAX_SAFE_INTEGER) - (b.last_activity_at ?? Number.MAX_SAFE_INTEGER)
    || a.project.localeCompare(b.project) || a.session_id.localeCompare(b.session_id));
}

/** 報告の params。上限を超えたら末尾から落とし、complete を false、truncated に件数を残す。 */
export function buildDotsReportParams(input: {
  rows: readonly SessionWithProgress[];
  providers: ReadonlyMap<string, string>;
  nowMs: number;
  dedupeKey: string;
  maxBytes?: number;
}): DotsReportParams {
  const observations = sortRows(input.rows).map((row) => toObservation(row, input.providers.get(row.session_id), input.nowMs));
  const counts: Record<ObservedState, number> = { active: 0, idle: 0, waiting: 0, ended: 0, archived: 0, unknown: 0 };
  for (const observation of observations) counts[observation.state] += 1;
  const params: DotsReportParams = {
    kind: "session_observations",
    schemaVersion: SCHEMA_VERSION,
    dedupe_key: input.dedupeKey,
    snapshot: {
      snapshotId: input.dedupeKey, source: "cc", complete: true,
      count: observations.length, total: observations.length, observedAt: isoSeconds(input.nowMs),
    },
    counts,
    observations,
    truncated: 0,
  };
  const maxBytes = input.maxBytes ?? DOTS_REPORT_PARAMS_MAX_BYTES;
  while (params.observations.length > 0 && byteLength(params) > maxBytes) {
    params.observations = params.observations.slice(0, -1);
    params.truncated = observations.length - params.observations.length;
    params.snapshot.count = params.observations.length;
    params.snapshot.complete = false;
  }
  return params;
}

/** 件名。手当てが要る (停止・応答なし・人間の判断待ち) 数は Cc の分類から数える。 */
export function renderDotsReportTitle(rows: readonly Pick<SessionWithProgress, "status">[]): string {
  const attention = rows.filter((row) => row.status === "stalled" || row.status === "unresponsive" || row.status === "human_wait").length;
  return attention > 0
    ? `動いているセッションの定期報告 (${rows.length} 件、手当てが要る ${attention} 件)`
    : `動いているセッションの定期報告 (${rows.length} 件)`;
}

export const DOTS_REPORT_BODY = [
  "Cc で今動いているセッションの観測です。DUET.md「Duet セッション受け口の設計案」の項目に合わせています。params.observations が 1 セッション 1 件の観測 (eventId・revision・state など)、params.snapshot が取込単位 (snapshotId・complete・件数) です。",
  "受け取ったら ack し、取得元 cc の観測として revision を比べて取り込み、result を done で返してください。summary には気になる点 (idle や waiting のセッションなど) を 400 字以内で、無ければ「特記なし」と書いてください。",
  "complete が false の回は一覧が欠けています。載っていないセッションを終了扱いにしないでください。ended は Cc がまだ送っていません。",
  "これは通知です。この指令でセッションへの指示・Actio への書き込み・送信など、ほかの操作はしないでください。受け取られないまま次の報告が来たら、Cc が古い報告を閉じます。",
].join("\n");
