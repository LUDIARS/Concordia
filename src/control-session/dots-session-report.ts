/**
 * dots へのアクティブなセッションの定期報告 (純関数)。
 * 報告の要否・重複判定キー・params の中身 (許可リストの項目だけ、8000 バイト以内) を決める。
 * 登録・前回の報告の後始末・状態の保存は dots-session-report-dispatch.ts が行う。
 *
 * 2026-12-13 neco 指示「dotsにアクティブなセッション情報の定期報告を入れる」。
 * 管制チャンネルの毎時まとめ (§7) は Discord への進捗の配達停止 (discord-progress-status-silence.md) で
 * 投稿されなくなったので、同じ材料を指令ブリッジで dots へ届ける。
 *
 * @implements spec/feature/control-session.md §14 dots への定期報告 (CC-CTL-INV-11 / CC-CTL-INV-12)
 */
import { SESSION_STATUS_LABEL, SESSION_STATUS_ORDER, type SessionActivityStatus } from "../control/session-classify.js";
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

const TASK_HEAD_CHARS = 120;
const STEP_HEAD_CHARS = 80;
const REASON_CHARS = 120;
const MAX_TASK_REFS = 3;
const JST_OFFSET_MS = 9 * 60 * 60 * 1000;

export interface DotsReportState {
  instruction_id: string | null;
  registered_at: number | null;
}

export type DotsReportDecision =
  | { kind: "skip"; reason: "disabled" | "not_due" }
  | { kind: "register"; dedupeKey: string };

export interface DotsReportSession {
  session_id: string;
  project: string;
  branch: string | null;
  status: SessionActivityStatus | null;
  status_label: string;
  status_reason: string | null;
  idle_minutes: number | null;
  current_task: string | null;
  work_phase: string;
  steps_completed: number;
  steps_total: number;
  current_step: string | null;
  followup_rate: number | null;
  tasks: Array<{ reference: string; status: string }> | "unavailable";
}

export interface DotsReportParams {
  [key: string]: unknown;
  kind: "active_sessions";
  dedupe_key: string;
  reported_at: string;
  interval_minutes: number;
  total: number;
  counts: Record<string, number>;
  sessions: DotsReportSession[];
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

function head(text: string | null | undefined, max: number): string | null {
  if (!text) return null;
  const first = text.split(/\r?\n/).find((line) => line.trim() !== "")?.trim() ?? "";
  if (!first) return null;
  return first.length > max ? `${first.slice(0, max)}…` : first;
}

function statusRank(status: SessionActivityStatus | null): number {
  if (status === null) return SESSION_STATUS_ORDER.length;
  return SESSION_STATUS_ORDER.indexOf(status);
}

/** 1 セッションを許可リストの項目だけに詰める。transcript・会話本文・リンク・鍵は持たない。 */
export function toReportSession(row: SessionWithProgress, nowMs: number): DotsReportSession {
  const current = row.plan.steps.find((step) => step.status === "in_progress") ?? null;
  return {
    session_id: row.session_id,
    project: row.project,
    branch: row.branch,
    status: row.status,
    status_label: row.status ? SESSION_STATUS_LABEL[row.status] : "未分類",
    status_reason: head(row.status_reason, REASON_CHARS),
    idle_minutes: row.last_activity_at === null ? null : Math.max(0, Math.floor((nowMs / 1000 - row.last_activity_at) / 60)),
    current_task: head(row.current_task, TASK_HEAD_CHARS),
    work_phase: row.plan.work_phase.label,
    steps_completed: row.progress.steps_completed,
    steps_total: row.progress.steps_total,
    current_step: head(current?.text, STEP_HEAD_CHARS),
    followup_rate: row.progress.followup_rate,
    tasks: row.progress.tasks.state === "ok"
      ? row.progress.tasks.items.slice(0, MAX_TASK_REFS).map((item) => ({ reference: item.reference, status: item.status }))
      : "unavailable",
  };
}

function byteLength(value: unknown): number {
  return Buffer.byteLength(JSON.stringify(value), "utf8");
}

/**
 * 報告の params。人の手当てが要る順 (停止 → 応答なし → 人間の判断待ち → … → 作業中 → 未分類)、
 * 同じ分類では無活動の長い順に並べ、上限を超えたら末尾から落として truncated に件数を残す。
 */
export function buildDotsReportParams(input: {
  rows: readonly SessionWithProgress[];
  nowMs: number;
  intervalMinutes: number;
  dedupeKey: string;
  maxBytes?: number;
}): DotsReportParams {
  const sessions = input.rows
    .map((row) => toReportSession(row, input.nowMs))
    .sort((a, b) => statusRank(a.status) - statusRank(b.status)
      || (b.idle_minutes ?? -1) - (a.idle_minutes ?? -1)
      || a.project.localeCompare(b.project) || a.session_id.localeCompare(b.session_id));
  const counts: Record<string, number> = {};
  for (const session of sessions) counts[session.status ?? "unclassified"] = (counts[session.status ?? "unclassified"] ?? 0) + 1;
  const params: DotsReportParams = {
    kind: "active_sessions",
    dedupe_key: input.dedupeKey,
    reported_at: new Date(input.nowMs).toISOString().replace(/\.\d{3}Z$/, "Z"),
    interval_minutes: input.intervalMinutes,
    total: sessions.length,
    counts,
    sessions,
    truncated: 0,
  };
  const maxBytes = input.maxBytes ?? DOTS_REPORT_PARAMS_MAX_BYTES;
  while (params.sessions.length > 0 && byteLength(params) > maxBytes) {
    params.sessions = params.sessions.slice(0, -1);
    params.truncated = sessions.length - params.sessions.length;
  }
  return params;
}

export function renderDotsReportTitle(params: Pick<DotsReportParams, "total" | "counts">): string {
  const attention = (params.counts.stalled ?? 0) + (params.counts.unresponsive ?? 0) + (params.counts.human_wait ?? 0);
  return attention > 0
    ? `動いているセッションの定期報告 (${params.total} 件、手当てが要る ${attention} 件)`
    : `動いているセッションの定期報告 (${params.total} 件)`;
}

export const DOTS_REPORT_BODY = [
  "Cc で今動いているセッションの定期報告です。params.sessions が各セッション (プロジェクト・ブランチ・分類・無活動の分数・現在のタスク・プランの進み具合・紐付く Actio タスク) で、手当てが要る順に並んでいます。",
  "受け取ったら ack し、内容を把握したうえで result を done で返してください。summary には気になる点 (止まっている・応答がない・人間の判断を待っているセッションなど) を 400 字以内で、無ければ「特記なし」と書いてください。",
  "これは通知です。この指令でセッションへの指示・Actio への書き込み・送信など、ほかの操作はしないでください。受け取られないまま次の報告が来たら、Cc が古い報告を閉じます。",
].join("\n");
