/**
 * 依頼窓口 (/desk) と管制 (/control) が読む API の型と呼び出し (Cc v5)。
 * 画面は表示だけを持ち、ここで fetch する。
 */

import { adminTokenHeaders, sendWithAdminToken } from "../../lib/admin-token.js";
import { RESULT_UNKNOWN } from "../../lib/cc-request.js";
import { ownerClaudeHeaders } from "../../lib/owner-claude-view.js";

export type LaunchProposalKind = "owner-task" | "kaizen-fix" | "agent-request";
export type LaunchProposalState =
  | "pending"
  | "site_pending"
  | "approved"
  | "launched"
  | "launch_failed"
  | "dismissed"
  | "expired";
export type LaunchStage = "design" | "implement" | "refute";
export type LaunchCommander = "claude" | "neon";
export type LaunchTarget = "hq-pc" | `site:${string}`;

export interface LaunchExecutionTargetView {
  target: LaunchTarget;
  kind: "hq-pc" | "site";
  label: string;
  site_id: string | null;
  selectable: boolean;
  reason: string | null;
}

export interface LaunchProposalView {
  id: string;
  kind: LaunchProposalKind;
  source_key: string;
  project: string | null;
  title: string;
  body: string;
  task_reference: string | null;
  preferred_target: string | null;
  origin_ref: string | null;
  issuer: string | null;
  state: LaunchProposalState;
  selected_stages: LaunchStage[] | null;
  selected_commander: LaunchCommander | null;
  selected_target: LaunchTarget | null;
  run_note: string | null;
  ticket_id: string | null;
  launched_session_id: string | null;
  launch_error: string | null;
  dismiss_reason: string | null;
  target_site_id?: string | null;
  site_proposal_id?: string | null;
  hq_proposal_id?: string | null;
  created_at: number;
  updated_at: number;
  expires_at: number;
}

export interface LaunchProposalList {
  proposals: LaunchProposalView[];
  targets?: LaunchExecutionTargetView[];
  limit: number;
  offset: number;
}

export interface RunLaunchProposalResponse {
  proposal: LaunchProposalView;
  launched: boolean;
  forwarded?: boolean;
  target_site_id?: string | null;
  replayed: boolean;
  launch_origin?: string;
  spawn_id?: string;
}

export interface OwnerDeviceKeyView {
  id: string;
  name: string;
  issued_at: number;
  revoked_at: number | null;
  last_used_at: number | null;
}

export interface OwnerDeviceKeyList {
  keys: OwnerDeviceKeyView[];
}

export interface IssueOwnerDeviceKeyResponse {
  key: OwnerDeviceKeyView;
  device_key: string;
}

export interface DeskRequestView {
  id: string;
  request_key: string;
  origin: "web" | "discord";
  requester: string;
  provider: "claude" | "codex";
  body: string;
  state: "accepted" | "launching" | "launch_unknown" | "running" | "finished" | "launch_failed";
  session_id: string | null;
  project_code?: string | null;
  task_reference?: string | null;
  delegation_run_id?: string | null;
  child_session_id?: string | null;
  delivery?: "waiting" | "sending" | "sent" | "claimed" | null;
  routing_issue?: "project" | "launch" | "delivery" | null;
  error: string | null;
  created_at: number;
  updated_at: number;
  open_cards: number;
  links: { discord: string | null; web: string } | null;
}

export interface ControlCardView {
  id: string;
  source_kind: string;
  card_kind: "human_action" | "human_judgment";
  summary: string;
  human_action: string | null;
  session_id: string | null;
  project: string | null;
  link: string | null;
  state: "open" | "closed" | "discarded";
  raised_at: number;
  closed_at: number | null;
  discarded_at?: number | null;
  discard_reason?: "session_inactive" | "session_unresolved" | null;
  priority: "high" | "normal" | "low";
  assignee: string | null;
  remind_at: number | null;
  reminder_text: string | null;
  card_group: string | null;
  triaged_by: string | null;
  /** 個人のカードの持ち主 (C++ 版だけ)。 */
  owner_user_id?: string | null;
}

export interface PlanStep { text: string; status: "pending" | "in_progress" | "completed" }

export interface ControlCardList {
  cards: ControlCardView[];
  discarded_count?: number;
}

export interface AiWeeklyQuota {
  key: "chatgpt" | "claude" | "gemini" | "grok";
  provider: string;
  label: string;
  plan: string | null;
  usedWeeklyPct: number | null;
  remainWeeklyPct: number | null;
  resetWeeklyAt: number | null;
  sampledAt: number | null;
}

export interface SessionProgressRow {
  desk_request_id?: string | null;
  desk_task_reference?: string | null;
  gen5_stage?: string | null;
  session_id: string;
  project: string;
  branch: string | null;
  current_task: string | null;
  status: string | null;
  status_reason: string | null;
  last_activity_at: number | null;
  link?: string | null;
  plan: {
    steps: PlanStep[];
    desktop_plan_status: string | null;
    work_phase: { phase: string; label: string; design_summary: string };
  };
  progress: {
    steps_completed: number;
    steps_total: number;
    followup_rate: number | null;
    tasks: { state: "ok"; items: Array<{ reference: string; status: string; state: string }> } | { state: "unavailable" };
  };
}

export interface SprintView {
  dialogue_key: string;
  sprint_name: string;
  phase: string;
  held: boolean;
  closed: boolean;
  task_count: number;
  summary: string;
  actio_path: string;
}

export class ApiError extends Error {
  constructor(message: string, readonly status: number) { super(message); }
}

async function call<T>(path: string, init?: { method?: string; body?: unknown; signal?: AbortSignal; adminToken?: boolean; headers?: Record<string, string>; cache?: RequestCache }): Promise<T> {
  const send = (adminHeaders: Record<string, string>) => fetch(path, {
    method: init?.method ?? "GET",
    ...(init?.signal ? { signal: init.signal } : {}),
    ...(init?.cache ? { cache: init.cache } : {}),
    ...(init?.body === undefined
      ? (init?.adminToken || init?.headers ? { headers: { ...adminHeaders, ...init?.headers } } : {})
      : { headers: { "content-type": "application/json", ...adminHeaders, ...init?.headers }, body: JSON.stringify(init.body) }),
  });
  // 起動を伴う操作 (雑務の Continue) は管理トークンを付けて持ち主の操作であることを示す (personal-contract-auto-stop.md)。
  const response = init?.adminToken ? await sendWithAdminToken(send) : await send({});
  if (!response.ok) {
    const data = await response.json().catch(() => null) as { error?: unknown } | null;
    const code = typeof data?.error === "string" ? data.error : `HTTP ${response.status}`;
    throw new ApiError(code === "handler_timeout" ? RESULT_UNKNOWN : code, response.status);
  }
  return await response.json() as T;
}

/** 過去の雑務 (受付済みの run の読み取りと OK / Continue だけ。新規受付は依頼窓口へまとめた)。 */
export interface ChoreView {
  id: string; prompt: string; provider: "claude" | "codex"; status: string; cwd: string;
  output: string; error: string | null; spawn_id: string | null;
}

export const choresApi = {
  list: (signal?: AbortSignal) => call<{ runs: ChoreView[] }>("/v1/chores", { signal }),
  choose: (id: string, action: "ok" | "continue") => call<{ run: ChoreView }>(`/v1/chores/${encodeURIComponent(id)}/choice`, { method: "POST", body: { action }, adminToken: true }),
};

export const controlApi = {
  latestQuotas: (signal?: AbortSignal) => call<{ providers: AiWeeklyQuota[] }>("/v1/cost/limits/latest", { signal, headers: ownerClaudeHeaders(), cache: "no-store" }),
  deskRequests: (signal?: AbortSignal) => call<{ requests: DeskRequestView[] }>("/v1/desk/requests", { signal }),
  deskRequest: (id: string, signal?: AbortSignal) => call<{ request: DeskRequestView; gen5Stage: { label: string; messageId: number } | null; projects?: Array<{ code: string; name: string }>; cards: Array<Pick<ControlCardView, "id" | "card_kind" | "summary" | "state" | "priority">> }>(`/v1/desk/requests/${encodeURIComponent(id)}`, { signal }),
  selectDeskProject: (id: string, project: string) =>
    call(`/v1/desk/requests/${encodeURIComponent(id)}/project`, { method: "POST", body: { project } }),
  retryDeskLaunch: (id: string) =>
    call(`/v1/desk/requests/${encodeURIComponent(id)}/retry-launch`, { method: "POST", adminToken: true }),
  submitDesk: (input: { client_request_id: string; body: string; provider: "claude" | "codex"; project?: string }) =>
    call<{ request: DeskRequestView; existing: boolean }>("/v1/desk/requests", { method: "POST", body: input }),
  cards: (state: "open" | "closed" | "all" | "discarded", signal?: AbortSignal) => call<ControlCardList>(`/v1/control/cards?state=${state}`, { signal }),
  updateCard: (id: string, patch: Record<string, unknown>) => call<{ card: ControlCardView }>(`/v1/control/cards/${encodeURIComponent(id)}`, { method: "PATCH", body: patch }),
  sessions: (signal?: AbortSignal) => call<{ items: SessionProgressRow[] }>("/v1/control/sessions", { signal }),
  sprints: (signal?: AbortSignal) => call<{ sprints: SprintView[] }>("/v1/control/sprints", { signal }),
  launchProposals: (signal?: AbortSignal, options?: { promptToken?: boolean }) =>
    call<LaunchProposalList>("/v1/launch-proposals", {
      signal,
      cache: "no-store",
      ...(options?.promptToken ? { adminToken: true } : { headers: adminTokenHeaders() }),
    }),
  launchProposalTargets: (signal?: AbortSignal, options?: { promptToken?: boolean }) =>
    call<{ targets: LaunchExecutionTargetView[] }>("/v1/launch-proposals/targets", {
      signal,
      cache: "no-store",
      ...(options?.promptToken ? { adminToken: true } : { headers: adminTokenHeaders() }),
    }),
  runLaunchProposal: (
    id: string,
    input: { stages: LaunchStage[]; commander: LaunchCommander; note?: string; request_id?: string; target?: LaunchTarget },
  ) =>
    call<RunLaunchProposalResponse>(`/v1/launch-proposals/${encodeURIComponent(id)}/run`, {
      method: "POST",
      body: input,
      adminToken: true,
    }),
  dismissLaunchProposal: (id: string, reason?: string) =>
    call<{ proposal: LaunchProposalView }>(`/v1/launch-proposals/${encodeURIComponent(id)}/dismiss`, {
      method: "POST",
      body: reason?.trim() ? { reason: reason.trim() } : {},
      adminToken: true,
    }),
  ownerDeviceKeys: (signal?: AbortSignal, options?: { promptToken?: boolean }) =>
    call<OwnerDeviceKeyList>("/v1/owner-device-keys", {
      signal,
      cache: "no-store",
      ...(options?.promptToken ? { adminToken: true } : { headers: adminTokenHeaders() }),
    }),
  issueOwnerDeviceKey: (name: string) =>
    call<IssueOwnerDeviceKeyResponse>("/v1/owner-device-keys", {
      method: "POST",
      body: { name },
      adminToken: true,
      cache: "no-store",
    }),
  revokeOwnerDeviceKey: (id: string) =>
    call<{ key: OwnerDeviceKeyView }>(`/v1/owner-device-keys/${encodeURIComponent(id)}/revoke`, {
      method: "POST",
      body: {},
      adminToken: true,
      cache: "no-store",
    }),
};
