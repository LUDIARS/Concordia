/**
 * Concordia API client. dev/prod とも同 origin を想定 (vite proxy).
 */

import { getTaskflowOverview } from './lib/taskflow-failure.js';
import { sendWithAdminToken } from './lib/admin-token.js';

const BASE = "";

/**
 * delegation の target_provider (論理プリセット) 一覧. backend
 * `src/db/delegation-repo.ts` の DelegationProvider と合わせる.
 * gemma4-12 = ローカル LLM レーン (旧名 gamma。 内部は codex CLI を Ollama 経由で起動。
 * 実 spawn CLI への解決は backend `src/control/provider-preset.ts`)。 新規追加時は backend を同時更新する.
 */
export type SpawnProvider = "claude" | "codex" | "codex-sdk" | "gemini" | "agy" | "grok" | "gemma4-12";

export interface DelegationInputSchemaItem {
  name: string;
  type: "string" | "number" | "boolean";
  required: boolean;
  description?: string;
  default?: string | number | boolean;
}

export interface DelegationOptionChoice {
  label: string;
  value: string;
  description?: string;
}

export interface DelegationOptionSuggestion {
  key: string;
  label: string;
  type: "select" | "string" | "boolean" | "number";
  description?: string;
  choices?: DelegationOptionChoice[];
}

/** Monitor の spawn フォームが使う delegation テンプレ (GET /v1/delegation/templates)。 */
export interface DelegationTemplateLite {
  id: string;
  call_name: string;
  title: string;
  description: string;
  target_provider: SpawnProvider;
  model: string | null;
  default_cwd: string | null;
  project: string | null;
  input_schema: DelegationInputSchemaItem[];
  is_active: boolean;
  emoji: string;
  call_only: boolean;
  sort_order: number;
  default_options?: Record<string, unknown>;
  runtime_options?: DelegationOptionSuggestion[];
}

/** delegation テンプレ / spawn が選べるモデル候補 (GET /v1/model-catalog)。 */
export type ModelCatalogProvider = "any" | "claude" | "codex" | "gemini" | "grok" | "gemma4-12";
export interface ModelCatalogItem {
  id: string;
  model_id: string;
  label: string;
  provider: ModelCatalogProvider;
  sort_order: number;
  is_active: boolean;
  created_at: number;
  updated_at: number;
}

export interface SessionWorkPhase {
  phase: "design" | "confirmation" | "implementation" | "adjustment" | "unknown";
  revision: number;
  design_summary: string;
  reason: string;
  approval_reference: string | null;
  updated_at: number | null;
}

/** 質問の payload と同じく、進捗と状態を 1 つの JSON で持つ。Discord には出さない。 */
export interface ProgressStatusDocument {
  kind: "progress_status";
  plan: {
    phase: "working" | "summary" | "waiting";
    status: string | null;
    steps: Array<{ content: string; status: "pending" | "in_progress" | "completed" }>;
    summary: { recap: string; ask: string | null; choices: string[]; blocked: boolean } | null;
    updated_at: number;
  } | null;
  work_phase: {
    phase: string;
    label: string;
    revision: number;
    design_summary: string;
    reason: string;
    approval_reference: string | null;
    updated_at: number | null;
  };
}

export interface SessionRow {
  category?: "taskflow" | "conversation";
  id: string;
  provider: string;
  repo_path: string;
  repo_origin: string | null;
  target_project?: string | null;
  branch: string | null;
  host: string;
  team_id?: string | null;
  /** 所属部署 (spec/feature/departments.md)。 null = 未配属。 */
  department_id?: string | null;
  started_at: number;
  ended_at: number | null;
  status: "active" | "ended" | "lost" | "abandoned";
  last_seen_at: number;
  current_task: string | null;
  work_phase?: SessionWorkPhase;
  progress_status?: ProgressStatusDocument;
  metadata: Record<string, any> | null;
  /**
   * 一覧応答で metadata から落としたキー (プロンプト全文級)。
   * 全文が要るときは単体取得か ?metadata=full を使う。
   */
  metadata_omitted_keys?: string[];
  sufficiency?: ProjectSufficiency;
}

export interface ProjectSufficiency {
  project: string;
  anatomia: {
    present: boolean;
    functions?: number;
    domains?: number;
    links?: number;
  };
  thaleia: {
    present: boolean;
    generatedAt?: string;
    specs?: number;
    implementedSpecs?: number;
    gapCount?: number;
  };
}

export interface SessionEvent {
  id: number;
  ts: number;
  kind: string;
  payload: any;
}

export interface SessionMessage {
  id: number; session_id: string; ts: number; edited_ts: number | null;
  author_type: "user" | "assistant" | "thinking" | "tool" | "task" | "system" | "delegation" | "question" | "permission" | "summary";
  author_label: string; author_platform: string | null; content: string;
  embeds: Array<{ title?: string; description?: string; fields?: Array<{ name: string; value: string }> }> | null;
  components: Array<Record<string, unknown>> | null; attachments: unknown[] | null;
  reference_id: number | null; metadata: Record<string, unknown> | null; dedupe_key: string | null;
}

export interface SessionTaskRecord {
  id: number;
  session_id: string;
  task_text: string;
  status: "pending" | "in_progress" | "completed";
}

export interface SessionTestingClaim {
  id: number;
  session_id: string;
  service: string;
  note: string;
  branch: string | null;
}

/** Discord 配達の停止判定 (GET /v1/discord/relay-health、 spec/feature/discord-relay-health.md)。 */
export interface RelayDropCount {
  reason: string;
  count: number;
  lastAt: number;
}

export interface RelaySessionHealth {
  sessionId: string;
  channelId: string;
  state: "ok" | "pending" | "stalled";
  undelivered: number;
  oldestUndeliveredId: number | null;
  oldestUndeliveredTs: number | null;
  skippedBeforeDelivery: number;
  lastDeliveredTs: number | null;
  drops: RelayDropCount[];
  likelyReasons: string[];
}

export interface RelayHealthPayload {
  generatedAt: number;
  graceSec: number;
  windowSec: number;
  summary: { ok: number; pending: number; stalled: number };
  sessions: RelaySessionHealth[];
  totals: RelayDropCount[];
}

export interface MonitorPayload {
  active: SessionRow[];
  lost: SessionRow[];
  recent_ended: SessionRow[];
  repos: Array<{ key: string; count: number }>;
}

export type TaskflowTaskStatus = "pending" | "delegated" | "done" | "cancelled";
export type TaskflowCiStatus = "unknown" | "pending" | "success" | "failure";

export interface TaskflowOverviewTask {
  path: string;
  repo_path: string;
  title: string;
  task: string;
  project: string;
  kind: string;
  status: TaskflowTaskStatus;
  created: string;
  assignee: string | null;
  source_session: string | null;
  session_status: SessionRow["status"] | null;
  parent_session_id: string | null;
  child_session_id: string | null;
  delegation_run_id: string | null;
  delegation_status: string | null;
  team_id: string | null;
  subsidiary_id: string | null;
  pr: { number: number; title: string; url: string | null; state: string } | null;
  ci_status: TaskflowCiStatus;
  /** 実行状況 (業務状態 status とは独立)。 spec/feature/task-workflow-v3.md CC-TF-EXEC-01 */
  execution?: TaskflowExecution;
}

export type TaskflowExecutionState =
  | "not_started" | "queued" | "launching" | "received" | "working" | "waiting" | "stopped" | "finished";

export interface TaskflowExecution {
  state: TaskflowExecutionState;
  received_at: number | null;
  current_action: { label: string; source: "tool" | "current_task"; at: number | null } | null;
  last_response: { text: string; at: number } | null;
  stop_reason: string | null;
  artifacts: Array<{ kind: "pr" | "branch"; label: string; url: string | null }>;
}

export interface TaskflowOverviewResult {
  generated_at: number;
  partial_reason?: string;
  fetched_at?: string | null;
  refreshing?: boolean;
  stale?: boolean;
  refresh_error?: string | null;
  counts: {
    total: number;
    pending: number;
    delegated: number;
    done: number;
    cancelled: number;
    ci_failure: number;
    ci_pending: number;
  };
  tasks: TaskflowOverviewTask[];
}

export interface FederationSiteView {
  site_id: string;
  name: string | null;
  status: "active" | "revoked";
  connection: "online" | "offline";
  connected_at: number | null;
  last_seen_at: number | null;
  last_connected_at: number | null;
  site_version: string | null;
  pending_events: number;
  created_at: number;
  revoked_at: number | null;
}

export interface FederationListResult {
  listener_enabled: boolean;
  sites: FederationSiteView[];
}

/** 承認インボックスの 1 項目 (spec/feature/approval-inbox.md §2)。 */
export interface InboxItem {
  key: string;
  kind: "ask-card" | "inquiry-ask-human" | "director-blocked" | "confirm-pending" | "design-plan-approval";
  summary: string;
  raised_at: number;
  elapsed_ms: number;
  session_id: string | null;
  case_id: string | null;
  repo_origin: string | null;
  pr_number: number | null;
  read_at: number | null;
  snoozed_until: number | null;
  snoozed: boolean;
}

export interface InboxResult {
  /** 未回答の実数。 スヌーズしても減らない。 */
  count: number;
  /** いま画面に出すべき件数 (スヌーズ中を除く)。 */
  active_count: number;
  items: InboxItem[];
}

/** Revisor の登録テスト (CC-PCR-RVTEST-01)。 */
export interface RevisorTestCase {
  name: string;
  command: string;
  args: string[];
  cwd: string;
  timeout_ms: number;
  kinds: string[] | null;
  runtime: boolean;
  always: boolean;
}

export type RevisorTestCaseInput = Pick<RevisorTestCase, "name" | "command" | "args">
  & Partial<Omit<RevisorTestCase, "name" | "command" | "args">>;

export interface RevisorTestCasesResult {
  repository?: string;
  test_cases: RevisorTestCase[];
}

/** 失敗時は API の error コード (例: revisor_test_case_last) を code に載せて投げる。 */
export class RevisorTestsError extends Error {
  constructor(readonly status: number, readonly code: string) {
    super(`${status} ${code}`);
  }
}

async function revisorTestsRequest<T>(
  method: "GET" | "POST" | "DELETE",
  code: string,
  name?: string,
  body?: unknown,
): Promise<T> {
  const path = `/v1/project-codes/${encodeURIComponent(code)}/revisor-tests`
    + (name === undefined ? "" : `/${encodeURIComponent(name)}`);
  const r = await fetch(`${BASE}${path}`, {
    method,
    ...(body === undefined ? {} : { headers: { "content-type": "application/json" }, body: JSON.stringify(body) }),
  });
  const json = await r.json().catch(() => null) as { error?: unknown } | null;
  if (!r.ok) throw new RevisorTestsError(r.status, typeof json?.error === "string" ? json.error : "unknown");
  return json as T;
}

async function get<T>(path: string): Promise<T> {
  const r = await fetch(`${BASE}${path}`);
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

async function post<T>(path: string, body: unknown): Promise<T> {
  const r = await fetch(`${BASE}${path}`, {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

async function put<T>(path: string, body: unknown): Promise<T> {
  const r = await fetch(`${BASE}${path}`, {
    method: "PUT",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

async function patch<T>(path: string, body: unknown): Promise<T> {
  const r = await fetch(`${BASE}${path}`, {
    method: "PATCH",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

async function del<T>(path: string): Promise<T> {
  const r = await fetch(`${BASE}${path}`, { method: "DELETE" });
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

/** 管理操作 (社員名簿の更新など)。 管理トークンを付け、 無い・違うと返されたら入力を求めて送り直す。 */
async function adminSend<T>(method: "POST" | "PUT" | "PATCH" | "DELETE", path: string, body?: unknown): Promise<T> {
  const r = await sendWithAdminToken((adminHeaders) => fetch(`${BASE}${path}`, {
    method,
    headers: { ...(body === undefined ? {} : { "content-type": "application/json" }), ...adminHeaders },
    ...(body === undefined ? {} : { body: JSON.stringify(body) }),
  }));
  if (!r.ok) throw new Error(`${r.status} ${path}`);
  return (await r.json()) as T;
}

type FieldSource = "db" | "env" | "none" | "default";

export interface BotRuntimeStatus {
  running: boolean;
  embedded_enabled: boolean;
  last_status: string | null;
  last_error: string | null;
}

export interface SlackConfigStatus {
  enabled: boolean;
  channel_id: string | null;
  bot_token_set: boolean;
  app_token_set: boolean;
  runtime: BotRuntimeStatus;
  source: {
    enabled: FieldSource;
    channel_id: FieldSource;
    bot_token: FieldSource;
    app_token: FieldSource;
  };
}

/** 起動者招待用の Discord ID → Slack ID 対応表の 1 行。 */
export interface SlackMemberMapEntry {
  discord_user_id: string;
  slack_user_id: string;
}

/** Revisor workflow token の状態。 値は返らず set 済みと出所だけ。 */
export interface RevisorConfigStatus {
  workflow_token_set: boolean;
  /** 出所は DB か未設定の 2 値だけ (env フォールバックは廃止)。 */
  source: "db" | "none";
}

export interface SlackBotActionResult {
  ok: boolean;
  status: string;
  error?: string;
}

export interface DiscordConfigStatus {
  enabled: boolean;
  guild_id: string | null;
  application_id: string | null;
  permission_requests_enabled: boolean;
  message_optimization_enabled: boolean;
  token_set: boolean;
  runtime: BotRuntimeStatus;
  source: {
    enabled: FieldSource;
    guild_id: FieldSource;
    application_id: FieldSource;
    permission_requests_enabled: FieldSource;
    message_optimization_enabled: FieldSource;
    token: FieldSource;
  };
}

export interface SkillSnapshot {
  id: number;
  repo_origin: string | null;
  repo_path: string;
  skill_name: string;
  ts: number;
  content_hash: string;
  size_bytes: number;
  line_count: number;
  section_count: number;
  source: string;
  poison_score: number;
  poison_reasons: string[];
  growth_score: number;
  growth_notes: string[];
  content_preview: string;
}

export interface ReportSummary {
  session_id: string;
  generated_at: number;
  duration_sec: number;
  bullets: any;
  summary_preview: string;
}

export interface SessionLogMeta {
  id: string;
  date: string;
  seq: number;
  title: string;
  projects: string[];
  deploy_notify?: Array<{ kind: "discord" | "slack" | "subsidiary-channel"; target: string; enabled: boolean }>;
  sections: string[];
  size_bytes: number;
  mtime: number;
  excerpt: string;
}
export interface SessionLogFull extends SessionLogMeta {
  content_md: string;
}
export interface SessionLogsList {
  root: string | null;
  total: number;
  total_matched: number;
  projects: Array<{ name: string; count: number }>;
  entries: SessionLogMeta[];
}

export interface RepoCleanupReport {
  name: string;
  path: string;
  default_branch: string | null;
  current_branch: string | null;
  actions: string[];
  deferred: string[];
  error: string | null;
}
export interface WsCleanupResult {
  apply: boolean;
  repos: RepoCleanupReport[];
  summary: { repos: number; actions: number; deferred: number; errors: number };
}

export interface PrItem {
  id: number;
  repo_origin: string;
  number: number;
  title: string;
  url: string | null;
  state: "draft" | "open" | "merged" | "closed";
  ci_status: "unknown" | "pending" | "success" | "failure";
  review_state: "none" | "needs_review" | "reviewing" | "approved" | "changes_requested";
  author_session_id: string | null;
  /** 旧 persona 機構の遺構カラム (常に null。過去行にのみ値が残る)。 */
  persona_name: string | null;
  additions: number | null;
  deletions: number | null;
  updated_at: number;
}

export interface PrQueueResult {
  generated_at: number;
  counts: {
    ready: number;
    needs_review: number;
    in_progress: number;
    merged_recent: number;
    total_active: number;
  };
  grouped: {
    ready: PrItem[];
    needs_review: PrItem[];
    in_progress: PrItem[];
    merged_recent: PrItem[];
  };
  queue: PrItem[];
}

export interface RepoWorktree {
  path: string;
  branch: string | null;
  is_main: boolean;
}
export interface RepoSessionRef {
  id: string;
  branch: string | null;
  status: string;
  current_task: string | null;
}
export interface RepoStatus {
  name: string;
  path: string;
  branch: string | null;
  detached: boolean;
  is_worktree: boolean;
  default_branch: string | null;
  on_default_branch: boolean;
  worktrees: RepoWorktree[];
  extra_worktree_count: number;
  /** HEAD 最終コミット時刻 (epoch 秒、 取れなければ null)。 */
  updated_at: number | null;
  sessions: RepoSessionRef[];
  error: string | null;
}

export interface HostSnapshot {
  sampled_at: number;
  host: { totalMem: number; usedMem: number; freeMem: number; cpuCount: number; loadPct: number | null };
  topProcesses: Array<{ name: string; rss: number; count: number }>;
  sessions: Array<{
    session_id: string;
    label: string;
    repo_path: string;
    status: string;
    rss: number;
    procCount: number;
    pid: number;
  }>;
}

/** クロスサービス cost-feed の集計 1 group (GET /v1/cost-feed)。 */
export interface CostAgg {
  /** group key: "(total)" / サービス名 / model id。 */
  key: string;
  sessions: number;
  calls: number;
  inputTokens: number;
  outputTokens: number;
  cacheReadTokens: number;
  cacheCreationTokens: number;
  costUsd: number;
}

export interface CostFeedReport {
  total: CostAgg;
  byService: CostAgg[];
  byModel: CostAgg[];
  /** 見えた最新 entry の ts (epoch ms)、空なら null。 */
  updatedAt: number | null;
}

// ── 自セッションコスト (/v1/cost) — Discord の「Concordia Monitor」「コスト」と同内容 ──
/** 1 組織 (本社 or 子会社) のコスト行。 */
export interface OrgCostRow {
  id: string | null;
  name: string;
  tokens: number;
  budget: number;
  blocked: boolean;
}
export interface OrgCostReport {
  headOffice: OrgCostRow;
  subsidiaries: OrgCostRow[];
  totalTokens: number;
  label: string;
}
/** 1 セッション (= 1 チャンネル) の現在の context/cost。 */
export interface ChannelCostRow {
  sessionId: string;
  channelId: string | null;
  provider: string;
  contextTokens: number | null;
  costTokens: number;
}
/** 1 会社の稼働セッション数と同時セッション上限 (spec/feature/usage-budgets.md §9)。 */
export interface CompanySessionCapRow {
  /** 子会社 id。 本社は null。 */
  subsidiary_id: string | null;
  name: string;
  active: number;
  /** 0 は上限なし。 */
  max: number;
  reached: boolean;
}
export interface CostOverview {
  windows: { daily: OrgCostReport; weekly: OrgCostReport };
  channels: ChannelCostRow[];
}
/** 時系列グラフ 1 点 (バケット)。 */
export interface UsageTimeseriesPoint {
  ts: number;
  sessions: number;
  contextTokens: number;
  spentTokens: number;
}
export interface UsageProviderTimeseriesPoint extends UsageTimeseriesPoint {
  provider: string;
}
export interface UsageTimeseries {
  bucketSec: number;
  points: UsageTimeseriesPoint[];
  providers: Record<string, UsageTimeseriesPoint[]>;
  providerPoints: UsageProviderTimeseriesPoint[];
}
export interface LimitTimeseriesPoint {
  ts: number;
  provider: string;
  plan: string | null;
  used5hPct: number | null;
  usedWeeklyPct: number | null;
  reset5hAt: number | null;
  resetWeeklyAt: number | null;
}
export interface LimitTimeseries {
  points: LimitTimeseriesPoint[];
  providers: Record<string, LimitTimeseriesPoint[]>;
}

// ── Library Hygiene (メモリ/スキル整理) ──────────────────────────────
export interface LibraryBlockFlags {
  orphanIndex?: boolean;
  orphanFile?: boolean;
  duplicateName?: boolean;
  stale?: boolean;
  oversize?: boolean;
  poison?: string[];
}
export interface LibraryBlock {
  id: string;
  sourceId: string;
  kind: "memory" | "skill";
  name: string;
  title: string;
  description: string;
  relPath: string;
  size_bytes: number;
  line_count: number;
  mtime: number;
  flags: LibraryBlockFlags;
  indexLine?: string;
}
export interface LibrarySource {
  id: string;
  kind: "memory" | "skill";
  sourceKind: "central-memory" | "project-memory" | "global-skill" | "project-skill";
  label: string;
  rootDir: string;
  indexPath?: string;
  indexLineCount?: number;
  indexBytes?: number;
  blocks: LibraryBlock[];
}
export interface LibraryFinding {
  level: "warn" | "info";
  code: string;
  message: string;
  sourceId?: string;
  blockId?: string;
}
export interface LibrarySnapshot {
  scannedAt: number;
  sources: LibrarySource[];
  summary: {
    totalSources: number;
    totalBlocks: number;
    totalBytes: number;
    memoryBlocks: number;
    skillBlocks: number;
  };
  findings: LibraryFinding[];
}
export interface LibrarySuggestion {
  kind: "contradiction" | "merge" | "archive" | "shorten" | "split";
  message: string;
  blockIds: string[];
  rationale?: string;
}
export interface LibraryAnalyzeResult {
  disabled: boolean;
  model: string;
  suggestions: LibrarySuggestion[];
  error?: string;
}
export interface ArchivePlanItem {
  blockId: string;
  name: string;
  action: "move-and-deindex" | "deindex-only" | "move";
  from: string | null;
  to: string | null;
  indexLineRemoved: boolean;
  warnings: string[];
  ok: boolean;
}
export interface ArchiveResponse {
  applied: boolean;
  items: ArchivePlanItem[];
  notFound: Array<{ sourceId: string; name: string }>;
}
export interface ArchivedRecord {
  ts: number;
  blockId: string;
  name: string;
  kind: "memory" | "skill";
  relPath: string;
  archivedAs: string | null;
  indexLine?: string;
  reason?: string;
}

// ─── 設定レジストリ (/v1/admin/settings) ───────────────────────────────
// backend `src/config/settings/types.ts` と対。 secret は value を返さず set だけ来る。

export type SettingValueKind =
  | "boolean" | "integer" | "string" | "string-list" | "enum" | "secret" | "json";
export type SettingSource = "db" | "env" | "default" | "none";

export interface SettingItem {
  key: string;
  section: string;
  label: string;
  description: string;
  kind: SettingValueKind;
  envName: string | null;
  dbKey: string | null;
  defaultValue: unknown;
  editable: boolean;
  enumValues?: string[];
  minValue?: number;
  maxValue?: number;
  /** `kind: "string"` / `"secret"` の入力条件 (値全体に一致する正規表現) と、その人間向けの説明。 */
  stringPattern?: string;
  stringPatternDescription?: string;
  managedBy?: string;
  value: unknown;
  set?: boolean;
  source: SettingSource;
  /** 実効値が保存値と違うとき (個人契約で止めた機能など) の保存値と、その理由。 */
  storedValue?: unknown;
  effectiveNote?: string;
}

export interface SettingsSectionPayload {
  id: string;
  label: string;
  description: string;
  settings: SettingItem[];
}

export interface SettingsRejection {
  code: "unknown_key" | "not_editable" | "invalid_value" | "backend_unavailable";
  key: string;
  detail?: string;
  managedBy?: string;
}

export type SettingsUpdateOutcome =
  | { ok: true; sections: SettingsSectionPayload[] }
  | { ok: false; rejected: SettingsRejection[] };

/**
 * 汎用 `put()` は !ok で throw して本文を捨てるので、 拒否理由を UI に出すために
 * ここだけ個別に fetch する (どのキーがなぜ拒まれたかを見せないと直せない)。
 */
async function putSettings(updates: Record<string, unknown>): Promise<SettingsUpdateOutcome> {
  // 設定の更新は管理トークンで行為者を確かめる (backend src/api/admin-actor-guard.ts)。
  const r = await sendWithAdminToken((adminHeaders) => fetch(`${BASE}/v1/admin/settings`, {
    method: "PUT",
    headers: { "content-type": "application/json", ...adminHeaders },
    body: JSON.stringify({ updates }),
  }));
  const body = (await r.json().catch(() => null)) as
    | { sections?: SettingsSectionPayload[]; rejected?: SettingsRejection[] }
    | null;
  if (r.ok && body?.sections) return { ok: true, sections: body.sections };
  return { ok: false, rejected: body?.rejected ?? [{ code: "invalid_value", key: "", detail: `${r.status}` }] };
}

/** 月次予算 (spec/feature/usage-budgets.md)。 消費は今月に始まったセッションの累積トークン。 */
export type UsageBudgetScope = "user" | "team";
export interface UsageBudget {
  scope: UsageBudgetScope;
  target_id: string;
  limit_tokens: number;
  consumed_tokens: number;
  ratio: number;
  exhausted: boolean;
  updated_at: number;
}

/** ユーザーごとの今月の消費 (usage-budgets.md §6)。 倍率込み。 team_tokens = うちチーム予算から引いたぶん。 */
export interface UserMonthlyUsage {
  user_id: string;
  consumed_tokens: number;
  team_tokens: number;
  /** ユーザー予算があるときだけ (consumed_tokens はユーザー予算から引いた額)。 */
  budget: { limit_tokens: number; consumed_tokens: number; ratio: number; exhausted: boolean } | null;
}

/** 月次予算の役職ごとのコスト倍率 (usage-budgets.md §3.1)。 行が無い役職は 1。 */
/** 月次予算の属性 (Discord のロール) ごとのコスト倍率 (spec/feature/usage-budgets.md §3.1)。 */
export interface UsageBudgetRoleMultiplier {
  role_id: string;
  guild_id: string;
  multiplier: number;
  updated_by: string | null;
  updated_at: number;
}

/** 倍率を設定できる Discord のロール (Bot が在籍する guild ごと)。 */
export interface UsageBudgetDiscordRoleGuild {
  guild_id: string;
  guild_name: string;
  roles: Array<{ id: string; name: string }>;
}

export interface AutoLoopCounts {
  waiting: number;
  processing: number;
  humanReply: number;
  implementedReview: number;
  timedOut: number;
  failed: number;
}

export interface AutoLoopStatus {
  projects: Array<{ code: string; project: string; enabled: boolean; counts: AutoLoopCounts }>;
  categories: Array<{ label: string; enabled: boolean; available: boolean; counts: AutoLoopCounts }>;
  stampede: boolean;
  totals: AutoLoopCounts;
  slots: { used: number; limit: number };
  reportTime: string;
  timeZone: "Asia/Tokyo";
  tasksState: "loading" | "ready" | "stale";
  categoriesState: "loading" | "ready" | "stale";
}

/** ナレッジフローの監視チャンネルと自動受付の設定。 */
export interface KnowledgeChannelSettings {
  channels: { platform: string; team: string; channel: string }[];
  autoReceive: boolean;
}

export const api = {
  autoLoopStatus: () => get<AutoLoopStatus>("/v1/admin/auto-loop"),
  setAutoLoopProject: (code: string, enabled: boolean) =>
    adminSend<{ code: string; enabled: boolean }>("PUT", `/v1/admin/auto-loop/${encodeURIComponent(code)}`, { enabled }),
  setAutoLoopCategory: (label: string, enabled: boolean) =>
    adminSend<{ label: string; enabled: boolean }>("PUT", "/v1/admin/auto-loop/categories/toggle", { label, enabled }),
  setAutoLoopStampede: (enabled: boolean) =>
    adminSend<{ stampede: boolean }>("PUT", "/v1/admin/auto-loop/mode/stampede", { enabled }),
  knowledgeChannels: () => get<KnowledgeChannelSettings>("/v1/admin/knowledge-channels"),
  knowledgeChannelSet: (target:string,enabled:boolean) => post<KnowledgeChannelSettings>("/v1/admin/knowledge-channels",{target,enabled}),
  knowledgeAutoReceiveSet: (enabled:boolean) => put<KnowledgeChannelSettings>("/v1/admin/knowledge-channels/auto-receive",{enabled}),
  allSettings: () => get<{ sections: SettingsSectionPayload[] }>("/v1/admin/settings"),
  updateSettings: putSettings,
  health: () => get<{ ok: boolean; service: string; version: string }>("/health"),
  costFeed: () => get<CostFeedReport>("/v1/cost-feed"),
  costOverview: () => get<CostOverview>("/v1/cost/overview"),
  costSessionCaps: () => get<{ companies: CompanySessionCapRow[] }>("/v1/cost/session-caps"),
  costTimeseries: (opts?: { sinceSec?: number; bucketSec?: number }) => {
    const q = new URLSearchParams();
    if (opts?.sinceSec !== undefined) q.set("since", String(opts.sinceSec));
    if (opts?.bucketSec !== undefined) q.set("bucket", String(opts.bucketSec));
    const qs = q.toString();
    return get<UsageTimeseries>(`/v1/cost/timeseries${qs ? "?" + qs : ""}`);
  },
  costLimitTimeseries: (opts?: { sinceSec?: number }) => {
    const q = new URLSearchParams();
    if (opts?.sinceSec !== undefined) q.set("since", String(opts.sinceSec));
    const qs = q.toString();
    return get<LimitTimeseries>(`/v1/cost/limit-timeseries${qs ? "?" + qs : ""}`);
  },
  monitor: () => get<MonitorPayload>("/v1/monitor"),
  relayHealth: () => get<RelayHealthPayload>("/v1/discord/relay-health"),
  taskflowOverview: (opts: { teamId?: string; subsidiaryId?: string; headOffice?: boolean; signal?: AbortSignal } = {}) => {
    const q = new URLSearchParams();
    if (opts.teamId) q.set("team_id", opts.teamId);
    if (opts.subsidiaryId) q.set("subsidiary_id", opts.subsidiaryId);
    if (opts.headOffice) q.set("head_office", "1");
    const qs = q.toString();
    return getTaskflowOverview<TaskflowOverviewResult>(`${BASE}/v1/taskflow/overview${qs ? "?" + qs : ""}`, opts.signal);
  },
  metrics: () => get<{ snapshot: HostSnapshot | null }>("/v1/monitor/metrics"),
  session: (id: string) =>
    get<{ session: SessionRow; events: SessionEvent[] }>(`/v1/sessions/${encodeURIComponent(id)}`),
  // WebUI の入力 (source "web-ui") は持ち主の入力として個人契約のセッションへ届くので、管理トークンを付ける
  // (spec/feature/personal-contract-auto-stop.md)。
  sessionInject: (id: string, text: string, source?: string) =>
    adminSend<{ ok: boolean; ts: number }>("POST", `/v1/sessions/${encodeURIComponent(id)}/inject`, {
      text,
      ...(source ? { source } : {}),
    }),
  sessions: (opts: { teamId?: string } = {}) => {
    const q = new URLSearchParams();
    if (opts.teamId) q.set("team_id", opts.teamId);
    const qs = q.toString();
    return get<{ sessions: SessionRow[] }>(`/v1/sessions${qs ? "?" + qs : ""}`);
  },
  sessionMessages: (id: string, after?: number) => get<{ messages: SessionMessage[] }>(`/v1/sessions/${encodeURIComponent(id)}/messages${after ? `?after=${after}` : ""}`),
  sessionTasks: (id: string) => get<{ items: SessionTaskRecord[] }>(`/v1/sessions/${encodeURIComponent(id)}/tasks`),
  testingClaims: () => get<{ claims: SessionTestingClaim[] }>("/v1/testing"),
  sessionUnread: (id: string, clientId: string) => get<{ last_read_id: number; unread: number }>(`/v1/sessions/${encodeURIComponent(id)}/messages/unread?client_id=${encodeURIComponent(clientId)}`),
  inbox: (clientId: string) =>
    get<InboxResult>(`/v1/inbox?client_id=${encodeURIComponent(clientId)}`),
  inboxMarkRead: (clientId: string, key: string, read: boolean) =>
    post<{ ok: true }>(
      `/v1/inbox/${encodeURIComponent(key)}/read?client_id=${encodeURIComponent(clientId)}`,
      { read },
    ),
  inboxSnooze: (clientId: string, key: string, until: number | null) =>
    post<{ ok: true }>(
      `/v1/inbox/${encodeURIComponent(key)}/snooze?client_id=${encodeURIComponent(clientId)}`,
      { until },
    ),
  sessionMarkRead: (id: string, clientId: string, lastReadId: number) => post<{ ok: true; last_read_id: number }>(`/v1/sessions/${encodeURIComponent(id)}/messages/read`, { client_id: clientId, last_read_id: lastReadId }),
  sessionRename: (id: string, text: string) => post<{ ok: true }>(`/v1/sessions/${encodeURIComponent(id)}/title`, { text }),
  pushPublicKey: () => get<{ public_key: string }>("/v1/push/vapid-public-key"),
  pushSubscribe: (clientId: string, subscription: PushSubscriptionJSON) => post<{ ok: true }>("/v1/push/subscriptions", { client_id: clientId, subscription }),
  // fork は新しいセッションを起動する。持ち主の操作であることを管理トークンで示す。
  sessionFork: (id: string, body: { claude_uuid: string; cwd?: string; mode?: "tab" | "window" }) =>
    adminSend<{ ok: boolean; pid: number | null; command: string[] }>(
      "POST",
      `/v1/sessions/${encodeURIComponent(id)}/fork`,
      body,
    ),
  machinesList: () =>
    get<{
      machines: Array<{
        host: string;
        active: number;
        lost: number;
        ended: number;
        abandoned: number;
        last_seen_at: number;
      }>;
    }>("/v1/machines"),
  projectCodes: () =>
    get<{
      source: "concordia-db";
      categories: Array<{ name: string; entries: Array<[string, string]> }>;
    }>("/v1/project-codes"),
  projectCodesAdmin: () => get<ProjectCodesAdminResult>("/v1/project-codes/admin"),
  projectCodeRegister: (
    body: { code: string; repo_path: string; project?: string; repo_origin?: string; added_by?: string },
  ) =>
    post<{ project_code: { code: string }; created: boolean }>("/v1/project-codes", body),
  projectCodeUpdate: (
    code: string,
    body: {
      code?: string;
      project?: string;
      repo_path?: string;
      repo_origin?: string | null;
      domain_review?: boolean;
      ddd_enabled?: boolean;
      contract_enabled?: boolean;
      tests_required?: boolean;
      ontime_tests_required?: boolean;
      conflux_flow?: boolean;
      deploy_notify?: Array<{ kind: "discord" | "slack" | "cc-channel"; target: string }>;
      deploy_notification?: ProjectNotificationPreferenceInput;
      release_notification?: ProjectNotificationPreferenceInput;
    },
  ) => patch<{ project_code: { code: string } }>(`/v1/project-codes/${encodeURIComponent(code)}`, body),
  projectCodeDelete: (code: string) =>
    del<{ ok: boolean }>(`/v1/project-codes/${encodeURIComponent(code)}`),
  projectCodeAssignTeams: (code: string, teamIds: string[]) =>
    put<{ ok: boolean }>(`/v1/project-codes/${encodeURIComponent(code)}/team`, { team_ids: teamIds }),
  projectCodeAssignSubsidiaries: (code: string, subsidiaryIds: string[]) =>
    put<{ ok: boolean }>(`/v1/project-codes/${encodeURIComponent(code)}/subsidiary`, {
      subsidiary_ids: subsidiaryIds,
    }),
  projectCodeSetRevisorWorkflow: (code: string, workflow: "revisor" | "github") =>
    put<{ ok: boolean }>(`/v1/project-codes/${encodeURIComponent(code)}/revisor-workflow`, { workflow }),
  projectRevisorTests: (code: string) =>
    revisorTestsRequest<RevisorTestCasesResult>("GET", code),
  projectRevisorTestAdd: (code: string, testCase: RevisorTestCaseInput) =>
    revisorTestsRequest<RevisorTestCasesResult>("POST", code, undefined, testCase),
  projectRevisorTestRemove: (code: string, name: string) =>
    revisorTestsRequest<RevisorTestCasesResult>("DELETE", code, name),
  projectCodeSetGithubIssueWorkflow: (code: string, enabled: boolean) =>
    put<{ ok: boolean; github_issue_workflow: boolean }>(
      `/v1/project-codes/${encodeURIComponent(code)}/github-issue-workflow`,
      { enabled },
    ),
  projectCodeSetPublicIssues: (code: string, enabled: boolean) =>
    put<{ ok: boolean; public_issues: boolean }>(
      `/v1/project-codes/${encodeURIComponent(code)}/public-issues`,
      { enabled },
    ),
  githubIssueWorkflowStatus: () => get<GithubIssueWorkflowStatus>("/v1/admin/github"),
  /** repo を渡すとそのリポジトリ専用の secret を発行する (省略時は共通 secret)。 */
  githubIssueWorkflowSetSecret: (options: { secret?: string; repo?: string } = {}) =>
    put<{ ok: boolean; secret: string | null }>("/v1/admin/github/webhook-secret", {
      ...(options.secret ? { secret: options.secret } : {}),
      ...(options.repo ? { repo: options.repo } : {}),
    }),
  /**
   * secret を消す。 repo を渡すとそのリポジトリ専用だけ (省略時は共通 secret)。
   * @implements spec/feature/github-issue-workflow.md — webhook secret
   */
  githubIssueWorkflowClearSecret: (options: { repo?: string } = {}) =>
    del<{ ok: boolean }>(
      `/v1/admin/github/webhook-secret${options.repo ? `?repo=${encodeURIComponent(options.repo)}` : ""}`,
    ),
  /** @implements spec/feature/line-webhook-relay.md — 管理 API と設定画面 */
  lineWebhookChannels: () => get<{ channels: LineWebhookChannel[] }>("/v1/admin/line-webhook/channels"),
  /** 値は書き込むだけで、 応答は設定済みかどうかだけ。 */
  lineWebhookSetChannelSecret: (channel: string, field: LineChannelSecretField, value: string) =>
    put<{ ok: boolean }>(
      `/v1/admin/line-webhook/channels/${encodeURIComponent(channel)}/secrets/${field}`,
      { value },
    ),
  lineWebhookClearChannelSecret: (channel: string, field: LineChannelSecretField) =>
    del<{ ok: boolean }>(`/v1/admin/line-webhook/channels/${encodeURIComponent(channel)}/secrets/${field}`),
  lineWebhookServices: () => get<{ services: LineWebhookService[] }>("/v1/admin/line-webhook/services"),
  lineWebhookSetRelayToken: (service: string, value: string) =>
    put<{ ok: boolean }>(`/v1/admin/line-webhook/services/${encodeURIComponent(service)}/relay-token`, { value }),
  lineWebhookClearRelayToken: (service: string) =>
    del<{ ok: boolean }>(`/v1/admin/line-webhook/services/${encodeURIComponent(service)}/relay-token`),
  lineWebhookSetKeywords: (service: string, keywords: string[]) =>
    put<{ ok: boolean; keywords: string[] }>(
      `/v1/admin/line-webhook/services/${encodeURIComponent(service)}/keywords`,
      { keywords },
    ),
  /** push トークンを発行 (発行し直し) する。 平文はこの応答だけに入る。 */
  lineWebhookIssuePushToken: (service: string) =>
    post<{ ok: boolean; push_token: string; push_token_set: boolean }>(
      `/v1/admin/line-webhook/services/${encodeURIComponent(service)}/push-token`,
      {},
    ),
  lineWebhookClearPushToken: (service: string) =>
    del<{ ok: boolean }>(`/v1/admin/line-webhook/services/${encodeURIComponent(service)}/push-token`),
  lineWebhookSetPushEnabled: (service: string, enabled: boolean) =>
    put<{ ok: boolean; push_enabled: boolean }>(
      `/v1/admin/line-webhook/services/${encodeURIComponent(service)}/push-enabled`,
      { enabled },
    ),
  lineWebhookLinks: () => get<{ links: LineTalkLink[] }>("/v1/admin/line-webhook/links"),
  lineWebhookSetDefaultLink: (id: number) =>
    put<{ ok: boolean }>(`/v1/admin/line-webhook/links/${id}/default`, {}),
  lineWebhookRemoveLink: (id: number) => del<{ ok: boolean }>(`/v1/admin/line-webhook/links/${id}`),
  /** @implements spec/feature/discord-chat-relay.md — 中継トークン */
  discordChatRelayTargets: () =>
    get<{ targets: DiscordChatRelayTargetSecrets[] }>("/v1/admin/discord-chat-relay/targets"),
  /** 値は書き込むだけで、 応答は設定済みかどうかだけ。 */
  discordChatRelaySetToken: (target: string, value: string) =>
    put<{ ok: boolean }>(
      `/v1/admin/discord-chat-relay/targets/${encodeURIComponent(target)}/secrets/relay_token`,
      { value },
    ),
  discordChatRelayClearToken: (target: string) =>
    del<{ ok: boolean }>(`/v1/admin/discord-chat-relay/targets/${encodeURIComponent(target)}/secrets/relay_token`),
  githubIssueRuns: (limit = 50) =>
    get<{ runs: GithubIssueRun[] }>(`/v1/github/issue-runs?limit=${limit}`),
  githubIssueRunApprove: (id: string) =>
    post<{ ok: boolean; outcome: string }>(`/v1/github/issue-runs/${encodeURIComponent(id)}/approve`, {}),
  githubIssueRunReject: (id: string, reason: string) =>
    post<{ ok: boolean }>(`/v1/github/issue-runs/${encodeURIComponent(id)}/reject`, { reason }),
  githubIssueRunRetry: (id: string) =>
    post<{ ok: boolean }>(`/v1/github/issue-runs/${encodeURIComponent(id)}/retry`, {}),
  adminSpawn: (body: {
    provider?: SpawnProvider;
    /** delegation テンプレ call_name 起動。 指定時は provider/model/既定 cwd をテンプレから採用 */
    template?: string;
    /** template 起動時、 render したプロンプトを自動注入するか (既定 false = provider+model のみ) */
    inject_prompt?: boolean;
    /** inject_prompt 時の render 引数 */
    args?: Record<string, unknown>;
    options?: Record<string, unknown>;
    cwd?: string;
    branch?: string;
    worktree?: boolean;
    title?: string;
    mode?: "tab" | "window";
    /** 子会社セッションとして spawn (metadata.subsidiary_id へ焼かれる) */
    subsidiary_id?: string | null;
    /** 部署として spawn (未指定は会社の既定部署)。 部署の起動既定値が明示されなかった項目に入る */
    department?: string;
    /** project 限定 spawn: workspace roots 配下のプロジェクト名。 cwd 固定 + 範囲制限プロンプト注入 */
    project?: string;
    /** 自由テキストの初回プロンプト */
    prompt?: string;
  }) =>
    // WebUI からの起動は持ち主の操作。管理トークンが一致したときだけ個人契約で起動する
    // (spec/feature/personal-contract-auto-stop.md)。
    adminSend<{
      ok: boolean;
      pid: number | null;
      command: string[];
      injected_prompt?: boolean;
      run_id?: string;
      project?: string | null;
      cwd?: string | null;
      branch?: string | null;
      worktree_path?: string | null;
      worktree_created?: boolean;
      error?: string;
    }>(
      "POST",
      "/v1/admin/spawn-session",
      body,
    ),
  delegationTemplates: () =>
    get<{ templates: DelegationTemplateLite[] }>("/v1/delegation/templates"),
  delegationOptions: (provider: SpawnProvider, model?: string | null) => {
    const params = new URLSearchParams({ provider });
    if (model && model.trim()) params.set("model", model.trim());
    return get<{ provider: SpawnProvider; model: string | null; suggestions: DelegationOptionSuggestion[] }>(
      `/v1/delegation/options?${params.toString()}`,
    );
  },
  // ── model catalog (delegation テンプレ / spawn が選べるモデル候補) ──
  modelCatalogList: (includeInactive = false) =>
    get<{ models: ModelCatalogItem[] }>(`/v1/model-catalog${includeInactive ? "?all=1" : ""}`),
  modelCatalogCreate: (body: {
    model_id: string;
    label?: string;
    provider?: ModelCatalogProvider;
    sort_order?: number;
    is_active?: boolean;
  }) => post<{ model: ModelCatalogItem }>("/v1/model-catalog", body),
  modelCatalogUpdate: (id: string, body: {
    model_id?: string;
    label?: string;
    provider?: ModelCatalogProvider;
    sort_order?: number;
    is_active?: boolean;
  }) => patch<{ model: ModelCatalogItem }>(`/v1/model-catalog/${encodeURIComponent(id)}`, body),
  modelCatalogDelete: (id: string) =>
    del<{ ok: boolean }>(`/v1/model-catalog/${encodeURIComponent(id)}`),
  adminStop: (id: string) =>
    post<{ ok: boolean; pid: number }>(`/v1/admin/stop-session/${encodeURIComponent(id)}`, {}),
  discordBotStart: () =>
    post<{ ok: boolean; status: string; error?: string }>("/v1/admin/discord/start", {}),
  discordBotStop: () =>
    post<{ ok: boolean; status: string; error?: string }>("/v1/admin/discord/stop", {}),
  discordBotRestart: () =>
    post<{ ok: boolean; status: string; error?: string }>("/v1/admin/discord/restart", {}),
  discordConfigGet: () => get<DiscordConfigStatus>("/v1/admin/discord/config"),
  discordConfigSet: (body: {
    enabled?: boolean;
    guild_id?: string | null;
    application_id?: string | null;
    token?: string | null;
    permission_requests_enabled?: boolean;
    message_optimization_enabled?: boolean;
  }) =>
    put<{ ok: boolean; status: DiscordConfigStatus; restart: SlackBotActionResult }>(
      "/v1/admin/discord/config",
      body,
    ),
  slackConfigGet: () => get<SlackConfigStatus>("/v1/admin/slack/config"),
  slackConfigSet: (body: {
    enabled?: boolean;
    channel_id?: string | null;
    bot_token?: string | null;
    app_token?: string | null;
  }) =>
    put<{ ok: boolean; status: SlackConfigStatus; restart: SlackBotActionResult }>(
      "/v1/admin/slack/config",
      body,
    ),
  revisorConfigGet: () => get<RevisorConfigStatus>("/v1/admin/revisor/config"),
  // workflow_token: null = クリア (未設定へ) / undefined = 据え置き
  revisorConfigSet: (body: { workflow_token?: string | null }) =>
    put<RevisorConfigStatus>("/v1/admin/revisor/config", body),
  slackMemberMapGet: () => get<{ entries: SlackMemberMapEntry[] }>("/v1/admin/slack/member-map"),
  slackMemberMapSet: (entries: SlackMemberMapEntry[]) =>
    put<{ entries: SlackMemberMapEntry[] }>("/v1/admin/slack/member-map", { entries }),
  slackBotStart: () => post<SlackBotActionResult>("/v1/admin/slack/start", {}),
  slackBotStop: () => post<SlackBotActionResult>("/v1/admin/slack/stop", {}),
  slackBotRestart: () => post<SlackBotActionResult>("/v1/admin/slack/restart", {}),
  sessionRequestStat: (id: string) =>
    post<{ ok: boolean; enqueued: boolean; reason?: string }>(
      `/v1/sessions/${encodeURIComponent(id)}/request-stat`,
      {},
    ),
  sessionRequestTitle: (id: string) =>
    post<{ ok: boolean; enqueued: boolean; reason?: string }>(
      `/v1/sessions/${encodeURIComponent(id)}/request-title`,
      {},
    ),
  // 許可応答と回答は管理トークンで持ち主の操作かを確かめる (backend src/api/sessions/qa-actor.ts)。
  permissionRespond: (id: string, body: { request_id: string; decision: "allow" | "deny" | "ask"; reason?: string }) =>
    adminSend<{ ok: boolean }>("POST", `/v1/sessions/${encodeURIComponent(id)}/permission-response`, body),
  answerQuestion: (
    id: string,
    body:
      | { question_id: number; answer_index: number }
      | { question_id: number; answer_indices: number[] }
      | { question_id: number; other_text: string },
  ) =>
    adminSend<{ ok: boolean; ts: number }>("POST", `/v1/sessions/${encodeURIComponent(id)}/answer-question`, body),
  resolveQuestion: (id: string, questionId: number) =>
    post<{ ok: boolean }>(
      `/v1/sessions/${encodeURIComponent(id)}/pending-question/${encodeURIComponent(String(questionId))}/resolve`,
      {},
    ),
  sessionTranscript: (
    id: string,
    opts: { since_id?: number; limit?: number; tail?: boolean } = {},
  ) => {
    const qs = new URLSearchParams();
    if (opts.since_id !== undefined) qs.set("since_id", String(opts.since_id));
    if (opts.limit !== undefined) qs.set("limit", String(opts.limit));
    if (opts.tail) qs.set("tail", "1");
    const qstr = qs.toString();
    return get<{
      session_id: string;
      total: number;
      entries: Array<{ id: number; seq: number; ts: number; kind: string; payload: unknown }>;
      next_since_id: number;
    }>(`/v1/sessions/${encodeURIComponent(id)}/transcript${qstr ? `?${qstr}` : ""}`);
  },
  // /v1/chat の client は Chat ページ削除に伴い撤去した (backend は無変更で稼働中)。
  workRepos: () => get<{ root: string; roots: string[]; repos: RepoStatus[] }>("/v1/work/repos"),
  prsQueue: (repo?: string, author?: string) => {
    const q = new URLSearchParams();
    if (repo) q.set("repo", repo);
    if (author) q.set("author", author);
    const tail = q.toString();
    return get<PrQueueResult>(`/v1/prs${tail ? `?${tail}` : ""}`);
  },
  reportsList: (limit = 30) => get<{ reports: ReportSummary[] }>(`/v1/reports?limit=${limit}`),
  sessionLogsList: (opts: { project?: string; q?: string; limit?: number } = {}) => {
    const qs = new URLSearchParams();
    if (opts.project) qs.set("project", opts.project);
    if (opts.q) qs.set("q", opts.q);
    if (opts.limit !== undefined) qs.set("limit", String(opts.limit));
    const tail = qs.toString();
    return get<SessionLogsList>(`/v1/session-logs${tail ? `?${tail}` : ""}`);
  },
  sessionLog: (id: string) => get<SessionLogFull>(`/v1/session-logs/${encodeURIComponent(id)}`),
  federationList: () => get<FederationListResult>("/v1/federation"),
  federationCreateSite: (body: { site_id: string; name?: string | null }) =>
    post<{ ok: true; site_id: string; token: string }>("/v1/federation/sites", body),
  federationRevokeSite: (siteId: string) =>
    post<{ ok: true; site_id: string }>(`/v1/federation/sites/${encodeURIComponent(siteId)}/revoke`, {}),
  wsCleanupDryRun: () => get<WsCleanupResult>("/v1/admin/ws-cleanup"),
  wsCleanupApply: (body: { fetch?: boolean; delete_merged_remote_gone?: boolean } = {}) =>
    post<WsCleanupResult>("/v1/admin/ws-cleanup", { apply: true, ...body }),
  skillsList: () => get<{ skills: SkillSnapshot[] }>("/v1/skills"),
  skillsHistory: (repo_path: string, skill_name = "concordia") =>
    get<{ history: SkillSnapshot[] }>(
      `/v1/skills/history?repo_path=${encodeURIComponent(repo_path)}&skill_name=${encodeURIComponent(skill_name)}`,
    ),
  report: (id: string) =>
    get<{ session_id: string; summary_md: string; bullets: any; duration_sec: number }>(
      `/v1/reports/${encodeURIComponent(id)}`,
    ),
  statList: () =>
    get<{
      items: Array<{
        session_id: string;
        latest_ts: number;
        payload: Record<string, unknown>;
        session: SessionRow | null;
      }>;
    }>("/v1/stat"),
  statBySession: (id: string) =>
    get<{
      session: SessionRow;
      latest: { id: number; ts: number; payload: Record<string, unknown> } | null;
      history: Array<{ id: number; ts: number; payload: Record<string, unknown> }>;
    }>(`/v1/stat/${encodeURIComponent(id)}`),
  library: () => get<LibrarySnapshot>("/v1/library"),
  libraryContent: (sourceId: string, path: string, archived = false) =>
    get<{ path: string; content: string; truncated: boolean; size_bytes: number }>(
      `/v1/library/content?source=${encodeURIComponent(sourceId)}&path=${encodeURIComponent(path)}${archived ? "&archived=1" : ""}`,
    ),
  libraryArchived: (sourceId: string) =>
    get<{ source: string; archived: ArchivedRecord[] }>(
      `/v1/library/archived?source=${encodeURIComponent(sourceId)}`,
    ),
  libraryAnalyze: (home: string) => post<LibraryAnalyzeResult>("/v1/library/analyze", { home }),
  libraryArchive: (
    blocks: Array<{ sourceId: string; name: string }>,
    opts: { apply?: boolean; reason?: string } = {},
  ) => post<ArchiveResponse>("/v1/library/archive", { blocks, ...opts }),
  libraryRestore: (blocks: Array<{ sourceId: string; blockId: string }>) =>
    post<{ results: Array<{ ok: boolean; name: string; restoredTo: string | null; indexLineRestored: boolean; warnings: string[] }> }>(
      "/v1/library/restore",
      { blocks },
    ),

  // ── 部署 (spec/feature/departments.md) ──
  departmentsList: (opts: { subsidiaryId?: string | null; allOrganizations?: boolean; includeArchived?: boolean } = {}) => {
    const q = new URLSearchParams();
    if (opts.allOrganizations) q.set("all_organizations", "1");
    else if (opts.subsidiaryId) q.set("subsidiary_id", opts.subsidiaryId);
    if (opts.includeArchived) q.set("include_archived", "1");
    const qs = q.toString();
    return get<{ departments: Department[] }>(`/v1/departments${qs ? "?" + qs : ""}`);
  },
  departmentCreate: (body: DepartmentWrite & { name: string; slug: string; subsidiary_id?: string | null }) =>
    post<{ department: Department }>("/v1/departments", body),
  departmentUpdate: (id: string, body: DepartmentWrite) =>
    patch<{ department: Department }>(`/v1/departments/${encodeURIComponent(id)}`, body),
  departmentArchive: (id: string) => post<{ department: Department }>(`/v1/departments/${encodeURIComponent(id)}/archive`, {}),
  departmentRestore: (id: string) => post<{ department: Department }>(`/v1/departments/${encodeURIComponent(id)}/restore`, {}),

  // ── ユースケース・訂正・依頼者メモ (spec/feature/dialogue-context.md) ──
  useCaseFormats: () => get<{ formats: UseCaseFormat[] }>("/v1/use-cases/formats"),
  useCasesList: (includeArchived = false) =>
    get<{ use_cases: UseCase[] }>(`/v1/use-cases${includeArchived ? "?include_archived=1" : ""}`),
  useCaseCreate: (body: { name: string; slug: string; format: UseCaseFormatKey } & Partial<UseCaseWrite>) =>
    post<{ use_case: UseCase }>("/v1/use-cases", body),
  useCaseUpdate: (id: string, body: Partial<UseCaseWrite>) =>
    patch<{ use_case: UseCase }>(`/v1/use-cases/${encodeURIComponent(id)}`, body),
  useCaseArchive: (id: string) => post<{ use_case: UseCase }>(`/v1/use-cases/${encodeURIComponent(id)}/archive`, {}),
  useCaseRestore: (id: string) => post<{ use_case: UseCase }>(`/v1/use-cases/${encodeURIComponent(id)}/restore`, {}),
  useCaseDelete: (id: string) => del<{ ok: boolean }>(`/v1/use-cases/${encodeURIComponent(id)}`),
  useCaseCorrections: (id: string) =>
    get<{ corrections: UseCaseCorrection[] }>(`/v1/use-cases/${encodeURIComponent(id)}/corrections?include_inactive=1`),
  useCaseCorrectionCreate: (id: string, body: { correction: string; question?: string; subsidiary_id?: string | null }) =>
    post<{ correction: UseCaseCorrection }>(`/v1/use-cases/${encodeURIComponent(id)}/corrections`, body),
  useCaseCorrectionUpdate: (id: string, correctionId: string, body: { correction?: string; question?: string; active?: boolean }) =>
    patch<{ correction: UseCaseCorrection }>(
      `/v1/use-cases/${encodeURIComponent(id)}/corrections/${encodeURIComponent(correctionId)}`, body),
  useCaseCorrectionDelete: (id: string, correctionId: string) =>
    del<{ ok: boolean }>(`/v1/use-cases/${encodeURIComponent(id)}/corrections/${encodeURIComponent(correctionId)}`),
  requesterProfilesList: (subsidiaryId?: string | null) => get<{ profiles: RequesterProfile[] }>(
    `/v1/requester-profiles${subsidiaryId ? `?subsidiary_id=${encodeURIComponent(subsidiaryId)}` : ""}`,
  ),
  requesterProfileSave: (body: RequesterProfileWrite) => put<{ profile: RequesterProfile }>("/v1/requester-profiles", body),
  requesterProfileDelete: (id: string) => del<{ ok: boolean }>(`/v1/requester-profiles/${encodeURIComponent(id)}`),

  // ── 個人の AI 予算 (月間分と報酬分) ──
  personalBudgetPeople: (query: { subsidiaryId?: string | null; limit: number; offset: number }) =>
    get<PersonalBudgetPeoplePage>(
      `/v1/personal-budget/people?limit=${query.limit}&offset=${query.offset}`
        + (query.subsidiaryId ? `&subsidiary_id=${encodeURIComponent(query.subsidiaryId)}` : ""),
    ),
  personalBudgetLedger: (personId: string, query: { limit: number; offset: number }) =>
    get<PersonalBudgetLedgerPage>(
      `/v1/personal-budget/people/${encodeURIComponent(personId)}/ledger?limit=${query.limit}&offset=${query.offset}`,
    ),
  personalBudgetSetMonthlyLimit: (personId: string, monthlyTokenLimit: number | null) =>
    adminSend<{ person: { id: string } }>(
      "PUT", `/v1/personal-budget/people/${encodeURIComponent(personId)}/monthly-limit`,
      { monthly_token_limit: monthlyTokenLimit },
    ),
  personalBudgetAdjust: (body: PersonalBudgetAdjustment) => postPersonalBudgetAdjustment(body),

  // ── バグバウンティ (spec/feature/bug-bounty.md §8.2) ──
  bountyReports: (query: { status?: string; project?: string; company?: string; event?: string; limit: number; offset: number }) => {
    const params = new URLSearchParams({ limit: String(query.limit), offset: String(query.offset) });
    if (query.status) params.set("status", query.status);
    if (query.event) params.set("event", query.event);
    if (query.project) params.set("project", query.project);
    if (query.company) params.set("company", query.company);
    return get<BountyReportsPage>(`/v1/bounty/reports?${params}`);
  },
  bountyReport: (id: string) => get<{ report: BountyReportDetail }>(`/v1/bounty/reports/${encodeURIComponent(id)}`),
  bountyChangeJudgement: (id: string, body: BountyJudgementChange) =>
    post<{ ok: boolean }>(`/v1/admin/bounty/reports/${encodeURIComponent(id)}/judgement`, body),
  bountyDecideAppeal: (id: string, body: { uphold: boolean; verdict?: "accepted" | "duplicate" | "rejected"; duplicate_of?: string | null; reason: string }) =>
    post<{ ok: boolean }>(`/v1/admin/bounty/reports/${encodeURIComponent(id)}/appeal-decision`, body),
  bountyRetryTask: (id: string) => post<{ ok: boolean; created: boolean }>(`/v1/admin/bounty/reports/${encodeURIComponent(id)}/retry-task`, {}),
  bountyClose: (id: string, evidence: string) =>
    post<{ ok: boolean }>(`/v1/admin/bounty/reports/${encodeURIComponent(id)}/close`, { evidence }),
  bountyEvents: () => get<{ events: BountyEvent[] }>("/v1/bounty/events"),
  bountyCreateEvent: (body: BountyEventInput) => sendBountyEvent("POST", "/v1/admin/bounty/events", body),
  bountyUpdateEvent: (id: string, body: Partial<BountyEventInput>) =>
    sendBountyEvent("PATCH", `/v1/admin/bounty/events/${encodeURIComponent(id)}`, body),
  bountyEndEvent: (id: string) => sendBountyEvent("POST", `/v1/admin/bounty/events/${encodeURIComponent(id)}/end`, {}),
  bountyCocoiruKeyStatus: () => get<{ configured: boolean }>("/v1/admin/bounty/cocoiru-key"),
  bountySetCocoiruKey: (key: string | null) => put<{ configured: boolean }>("/v1/admin/bounty/cocoiru-key", { key }),

  // ── チーム (可視化 + ルールスコープ) ──
  teamsList: (subsidiaryId?: string) => get<{ teams: Team[] }>(
    `/v1/teams${subsidiaryId ? `?subsidiary_id=${encodeURIComponent(subsidiaryId)}` : ""}`,
  ),
  teamCreate: (body: { name: string; slug: string; subsidiary_id?: string | null; repos?: string[]; settings?: TeamSettings; rules_text?: string }) =>
    adminSend<{ team: Team }>("POST", "/v1/teams", body),
  teamUpdate: (id: string, body: Partial<{ name: string; slug: string; repos: string[]; settings: TeamSettings; rules_text: string }>) =>
    adminSend<{ team: Team }>("PATCH", `/v1/teams/${encodeURIComponent(id)}`, body),
  teamCost: (id: string, opts: { sinceSec?: number; bucketSec?: number } = {}) => {
    const q = new URLSearchParams();
    if (opts.sinceSec !== undefined) q.set("since", String(opts.sinceSec));
    if (opts.bucketSec !== undefined) q.set("bucket", String(opts.bucketSec));
    const qs = q.toString();
    return get<TeamCostSeries>(`/v1/teams/${encodeURIComponent(id)}/cost${qs ? "?" + qs : ""}`);
  },
  directorCases: (opts: { teamId?: string; limit?: number } = {}) => {
    const q = new URLSearchParams();
    if (opts.teamId) q.set("team_id", opts.teamId);
    if (opts.limit !== undefined) q.set("limit", String(opts.limit));
    const qs = q.toString();
    return get<{ cases: DirectorCaseSummary[] }>(`/v1/director/cases${qs ? "?" + qs : ""}`);
  },

  // ── 共通ハーネスルール (子会社ガードのポリシー) ──
  harnessRulesList: (all = false, teamId?: string) => {
    const q = new URLSearchParams();
    if (all) q.set("all", "1");
    if (teamId) q.set("team_id", teamId);
    const qs = q.toString();
    return get<{ rules: HarnessRule[] }>(`/v1/harness-rules${qs ? "?" + qs : ""}`);
  },
  harnessRuleCreate: (body: Partial<HarnessRule> & { kind: "allow" | "block"; description: string }) =>
    post<{ rule: HarnessRule }>("/v1/harness-rules", body),
  harnessRuleUpdate: (id: string, body: Partial<HarnessRule>) =>
    patch<{ rule: HarnessRule }>(`/v1/harness-rules/${encodeURIComponent(id)}`, body),
  harnessRuleDelete: (id: string) =>
    del<{ ok: boolean; error?: string }>(`/v1/harness-rules/${encodeURIComponent(id)}`),

  // ── 月次予算 (spec/feature/usage-budgets.md §6) ──
  usageBudgets: () => get<{ budgets: UsageBudget[] }>("/v1/usage-budgets"),
  usageBudgetUsers: () => get<{ month: string; users: UserMonthlyUsage[] }>("/v1/usage-budgets/users"),
  usageBudgetSet: (scope: UsageBudgetScope, targetId: string, limitTokens: number) =>
    adminSend<{ budget: UsageBudget }>("PUT", `/v1/usage-budgets/${scope}/${encodeURIComponent(targetId)}`, { limit_tokens: limitTokens }),
  usageBudgetRemove: (scope: UsageBudgetScope, targetId: string) =>
    adminSend<{ removed: boolean }>("DELETE", `/v1/usage-budgets/${scope}/${encodeURIComponent(targetId)}`),
  usageBudgetRoleMultipliers: () => get<{ multipliers: UsageBudgetRoleMultiplier[] }>("/v1/usage-budgets/role-multipliers"),
  usageBudgetDiscordRoles: () => get<{ guilds: UsageBudgetDiscordRoleGuild[] }>("/v1/usage-budgets/discord-roles"),
  usageBudgetRoleMultiplierSet: (roleId: string, guildId: string, multiplier: number) =>
    adminSend<{ multiplier: UsageBudgetRoleMultiplier }>("PUT", `/v1/usage-budgets/role-multipliers/${encodeURIComponent(roleId)}`, { guild_id: guildId, multiplier }),
  usageBudgetRoleMultiplierRemove: (roleId: string) =>
    adminSend<{ removed: boolean }>("DELETE", `/v1/usage-budgets/role-multipliers/${encodeURIComponent(roleId)}`),

  // ── 社員名簿 (役職権限登録リスト) ──
  staffList: () => get<StaffListResult>("/v1/staff"),
  staffCreate: (body: {
    platform: StaffPlatform;
    platform_user_id: string;
    role: StaffRole;
    display_name?: string;
    note?: string;
  }) => adminSend<{ member: StaffMember }>("POST", "/v1/staff", body),
  staffUpdate: (
    platform: StaffPlatform,
    userId: string,
    body: { role?: StaffRole; note?: string },
  ) => adminSend<{ member: StaffMember }>(
    "PATCH",
    `/v1/staff/${platform}/${encodeURIComponent(userId)}`,
    body,
  ),
  staffDelete: (platform: StaffPlatform, userId: string) =>
    adminSend<{ ok: boolean }>("DELETE", `/v1/staff/${platform}/${encodeURIComponent(userId)}`),

  // ── Revisor (ローカル PR レビューサービス) の local PR ──
  prsRevisor: () => get<RevisorLocalPrsResult>("/v1/prs/revisor"),

  // ── kind 別 Inject マニュアル (delegation 協調コンテキストへ差し込む作業マニュアル) ──
  injectManualsList: () => get<{ manuals: InjectManual[] }>("/v1/admin/inject-manuals"),
  injectManualUpdate: (kind: string, content: string) =>
    put<{ manual: InjectManual }>(`/v1/admin/inject-manuals/${encodeURIComponent(kind)}`, { content }),

  injectSourcesCatalog: () => get<InjectSourcesCatalog>("/v1/admin/inject-sources"),
  injectSourceGet: (id: string) => get<{ source: InjectSource }>(
    `/v1/admin/inject-sources/${encodeURIComponent(id)}`,
  ),
  injectSourceUpdate: (id: string, content: string, expectedRevision: string, expectedVersionId?: number | null) =>
    mutateInjectSource(id, "PUT", { content, expected_revision: expectedRevision, expected_version_id: expectedVersionId }),
  injectSourceRestore: (id: string, expectedRevision: string, expectedVersionId?: number | null) =>
    mutateInjectSource(id, "POST", { expected_revision: expectedRevision, expected_version_id: expectedVersionId }, "/restore"),
  injectSourceHistory: (id: string, before?: number | null) => get<InjectSourceHistoryPage>(
    `/v1/admin/inject-sources/${encodeURIComponent(id)}/history${before ? `?before=${before}` : ""}`,
  ),
  injectSourceHistoryVersion: (id: string, versionId: number) => get<InjectSourceHistoryDetail>(
    `/v1/admin/inject-sources/${encodeURIComponent(id)}/history/${versionId}`,
  ),
  injectSourceRestoreVersion: (id: string, versionId: number, expectedRevision: string, expectedVersionId?: number | null) =>
    mutateInjectSource(id, "POST", { expected_revision: expectedRevision, expected_version_id: expectedVersionId },
      `/history/${versionId}/restore`),
  injectSourceResolveFileOutcome: (id: string, operationId: string, expectedRevision: string,
    expectedVersionId?: number | null) => mutateInjectSource(id, "POST", {
      operation_id: operationId, expected_revision: expectedRevision, expected_version_id: expectedVersionId,
    }, "/history/file-outcome/resolve"),

  // ── ハーネス監査ログ (ローカルセッション強制ゲートの裏取り) ──
  harnessAudit: (
    params: { session_id?: string; decision?: HarnessAuditDecision; event?: HarnessAuditEvent; limit?: number } = {},
  ) => {
    const q = new URLSearchParams();
    if (params.session_id) q.set("session_id", params.session_id);
    if (params.decision) q.set("decision", params.decision);
    if (params.event) q.set("event", params.event);
    if (params.limit) q.set("limit", String(params.limit));
    const qs = q.toString();
    return get<HarnessAuditResponse>(`/v1/harness/audit${qs ? `?${qs}` : ""}`);
  },

  // ── 子会社 Delegation ──
  subsidiariesList: () => get<{ subsidiaries: SubsidiarySummary[] }>("/v1/subsidiaries"),
  serviceStatusSettings: (id: string) => get<{ selection: ServiceStatusSelection }>(`/v1/service-status/subsidiaries/${encodeURIComponent(id)}/settings`),
  serviceStatusCandidates: (id: string, sites: string[]) => get<ServiceStatusCandidates>(`/v1/service-status/subsidiaries/${encodeURIComponent(id)}/candidates?${new URLSearchParams([["selection", "explicit"], ...sites.map((site) => ["site", site])])}`),
  serviceStatusSave: (id: string, selection: ServiceStatusSelection) => put<{ selection: ServiceStatusSelection }>(`/v1/service-status/subsidiaries/${encodeURIComponent(id)}/settings`, selection),
  subsidiaryGet: (id: string) =>
    get<{ subsidiary: SubsidiarySummary; delegations: SubsidiaryDelegation[]; locks: SubsidiaryLock[]; requests: SubsidiaryRequest[]; teams: Team[] }>(
      `/v1/subsidiaries/${encodeURIComponent(id)}`,
    ),
  subsidiaryCreate: (body: SubsidiaryInput) => post<{ subsidiary: SubsidiarySummary }>("/v1/subsidiaries", body),
  subsidiaryUpdate: (id: string, body: Partial<SubsidiaryInput>) =>
    patch<{ subsidiary: SubsidiarySummary }>(`/v1/subsidiaries/${encodeURIComponent(id)}`, body),
  subsidiaryDeployProjectsUpdate: (id: string, projects: string[]) =>
    put<{ deploy_notify_projects: string[] }>(`/v1/subsidiaries/${encodeURIComponent(id)}/deploy-notify-projects`, { projects }),
  subsidiaryDeployNotifyUpdate: (id: string, body: Array<{ kind: "discord" | "slack" | "subsidiary-channel"; target: string; enabled: boolean }>) =>
    put<{ deploy_notify: Array<{ kind: string; target: string; enabled: boolean }> }>(`/v1/subsidiaries/${encodeURIComponent(id)}/deploy-notify`, body),
  subsidiaryDelete: (id: string) => del<{ ok: boolean }>(`/v1/subsidiaries/${encodeURIComponent(id)}`),
  // 所有 delegation: 1 件 upsert (可搬 JSON 貼付) / 削除 / 既定設定 / export(コピー) / clone。
  subsidiaryDelegationUpsert: (id: string, callName: string, body: PortableDelegation) =>
    put<{ delegation: SubsidiaryDelegation }>(
      `/v1/subsidiaries/${encodeURIComponent(id)}/delegations/${encodeURIComponent(callName)}`,
      body,
    ),
  subsidiaryDelegationDelete: (id: string, callName: string) =>
    del<{ ok: boolean }>(`/v1/subsidiaries/${encodeURIComponent(id)}/delegations/${encodeURIComponent(callName)}`),
  subsidiaryDelegationSetDefault: (id: string, callName: string) =>
    post<{ ok: boolean; delegations: SubsidiaryDelegation[] }>(
      `/v1/subsidiaries/${encodeURIComponent(id)}/delegations/${encodeURIComponent(callName)}/default`,
      {},
    ),
  subsidiaryDelegationExport: (id: string, callName: string) =>
    get<{ delegation: PortableDelegation }>(
      `/v1/subsidiaries/${encodeURIComponent(id)}/delegations/${encodeURIComponent(callName)}/export`,
    ),
  subsidiaryDelegationClone: (id: string, body: { call_name: string; as_call_name?: string; is_default?: boolean }) =>
    post<{ delegation: SubsidiaryDelegation }>(`/v1/subsidiaries/${encodeURIComponent(id)}/delegations/clone`, body),
  subsidiaryStart: (id: string) => post<{ ok: boolean; status: string; error?: string }>(`/v1/subsidiaries/${encodeURIComponent(id)}/start`, {}),
  subsidiaryStop: (id: string) => post<{ ok: boolean; status: string; error?: string }>(`/v1/subsidiaries/${encodeURIComponent(id)}/stop`, {}),
  subsidiaryRestart: (id: string) => post<{ ok: boolean; status: string; error?: string }>(`/v1/subsidiaries/${encodeURIComponent(id)}/restart`, {}),
  subsidiaryUnlock: (id: string, platform: string, userId: string) =>
    del<{ ok: boolean }>(`/v1/subsidiaries/${encodeURIComponent(id)}/locks/${encodeURIComponent(platform)}/${encodeURIComponent(userId)}`),
};

// ─── 社員名簿 (役職権限登録リスト) ───────────────────────────────────────────
// backend `src/staff/roles.ts` の StaffRole / StaffCapability と対応する。
// 役職を追加するときは backend を同時に更新する (固定語彙)。

export type StaffPlatform = "discord" | "slack";
export type StaffRole = "staff" | "manager" | "executive";
export type StaffCapability =
  | "converse"
  | "reaction_workflow"
  | "session_spawn"
  | "session_control"
  | "session_end"
  | "merge_pr"
  | "kill_switch"
  | "host_shell"
  | "knowledge_intake";

export interface StaffMember {
  platform: StaffPlatform;
  platform_user_id: string;
  display_name: string;
  /** サーバーでのプロファイル名 (Discord の guild nickname)。 空なら未取得。 */
  profile_name: string;
  role: StaffRole;
  note: string;
  first_seen_at: number;
  last_seen_at: number;
  updated_at: number;
}

export interface StaffListResult {
  members: StaffMember[];
  counts: Record<StaffPlatform, Record<StaffRole, number>>;
  /** 執行役員が 1 人も居ない = キルスイッチを誰も踏めない状態。 */
  has_executive: boolean;
  roles: Array<{
    role: StaffRole;
    label: string;
    capabilities: Array<{ capability: StaffCapability; label: string }>;
  }>;
  capabilities: Array<{
    capability: StaffCapability;
    label: string;
    min_role: StaffRole;
    min_role_label: string;
  }>;
}

/** Revisor local PR (GET /v1/prs/revisor)。 Revisor 側の camelCase をそのまま受ける。 */
export interface RevisorLocalPr {
  id: string;
  number: number;
  repository: string;
  title: string;
  author: string;
  sessionId?: string | null;
  status: string;
  checkStatus: string;
  draft?: boolean;
  headRef: string;
  baseRef: string;
  headSha: string;
  reviewedHeadSha?: string | null;
  reviewer?: string | null;
  labels?: string[];
  reasons?: string[];
  advisories?: string[];
  humanQuestion?: string | null;
  createdAt: string;
  updatedAt: string;
}

export interface RevisorLocalPrsResult {
  /** Revisor 読み取り口が未注入なら false (セクションを描かない)。 token 有無とは無関係。 */
  configured: boolean;
  /** Revisor WebUI の base URL (loopback)。 到達不能なら null。 */
  base_url: string | null;
  pull_requests: RevisorLocalPr[];
  error: string | null;
  /** 取得失敗の分類 (timeout / unreachable / http_error / invalid_response / lookup_failed)。 */
  error_reason?: "timeout" | "unreachable" | "http_error" | "invalid_response" | "lookup_failed" | null;
}

/** kind 別 Inject マニュアル (GET/PUT /v1/admin/inject-manuals)。 */
export interface InjectManual {
  kind: string;
  content: string;
  updated_at: number;
}

export interface InjectSourceSummary {
  id: string;
  label: string;
  workflow: string;
  case: string;
  target_kind: string;
  origin: "builtin_override" | "inject_manuals" | "delegation_templates" | "repo_file";
  source_path?: string;
  apply_scope: "next_startup_policy" | "next_session_start" | "next_delegation_launch" | "next_file_read";
  placeholders: string[];
  required_placeholders: string[];
  max_bytes: number;
  restorable: boolean;
  scope_kind?: "basic" | "extension";
  apply_when?: string;
}

export interface InjectSource extends InjectSourceSummary {
  content: string;
  revision: string;
  updated_at?: number | null;
  history_version_id?: number | null;
}

export interface InjectSourceHistoryVersion {
  version_id: number;
  target_id: string;
  parent_version_id: number | null;
  revision: string;
  content: string;
  actor: string;
  change_kind: string;
  created_at: number;
}

export interface InjectSourceHistoryPage {
  versions: Array<Omit<InjectSourceHistoryVersion, "content">>;
  next_before: number | null;
  pending: { operation_id: string; status: string; created_at: number; failure_reason: string | null } | null;
}

export interface InjectSourceHistoryDetail {
  version: InjectSourceHistoryVersion;
  parent: InjectSourceHistoryVersion | null;
}

export interface InjectSourcesCatalog {
  workflows: Array<{ id: string; label: string; cases?: Array<{ id: string; label: string }> }>;
  sources: InjectSourceSummary[];
}

export class InjectSourceConflictError extends Error {
  constructor(readonly source: InjectSource) {
    super("編集開始後に内容が更新されました");
  }
}

async function mutateInjectSource(
  id: string,
  method: "PUT" | "POST",
  body: { expected_revision: string; expected_version_id?: number | null; content?: string; operation_id?: string },
  suffix = "",
): Promise<{ source: InjectSource }> {
  const path = `/v1/admin/inject-sources/${encodeURIComponent(id)}${suffix}`;
  const response = await fetch(`${BASE}${path}`, {
    method,
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  });
  if (response.status === 409) {
    const conflict = await response.json() as { source?: InjectSource };
    if (conflict.source) throw new InjectSourceConflictError(conflict.source);
  }
  if (!response.ok) {
    const failure = await response.json().catch(() => null) as { error?: string; detail?: unknown } | null;
    throw new Error(`${response.status} ${failure?.error ?? path}${failure?.detail ? `: ${JSON.stringify(failure.detail)}` : ""}`);
  }
  return await response.json() as { source: InjectSource };
}

export interface HarnessRule {
  id: string;
  kind: "allow" | "block";
  title: string;
  description: string;
  enabled: boolean;
  builtin: boolean;
  sort_order: number;
  created_at: number;
  updated_at: number;
  /** null = グローバル (全チーム共通)。 backend harness_rules.team_id と対。 */
  team_id: string | null;
}

// ─── チーム (/v1/teams) — backend src/api/teams.ts と対 ─────────────────────
export interface TeamSettings {
  revisor_lane?: "local" | "github";
  pr_rules?: { base: string; push: "revisor" };
  test_policy?: "confirm-queue" | "custos-unity";
  worktree?: "allowed" | "repo-root-only";
  visibility?: "public" | "private";
}

export interface TeamMetrics {
  goal_count: number;
  active_case_count: number;
  active_session_count: number;
  today_cost_tokens: number;
}

export type DepartmentOutputMode = "inherit" | "on" | "off";
export type DepartmentOutputItem = "thinking" | "status_card" | "session_info_card" | "cost_report"
  | "intermediate" | "inject_transcript" | "context_usage" | "session_end_report" | "working_post";

export interface DepartmentSettings {
  launch: { template?: string; provider?: string; model?: string; reasoning_effort?: string; project?: string };
  projects: string[];
  output: Record<"thinking" | "status_card" | "session_info_card" | "cost_report", DepartmentOutputMode>
    & Partial<Record<DepartmentOutputItem, DepartmentOutputMode>>;
  /** プライベート相談 (tech-consultation.md §4)。 古い保存値には無い。 */
  private?: { enabled: boolean; approver_min_role: "manager" | "executive" };
  /** 月次予算の数え方 (usage-budgets.md §3.1)。 消費 × cost_multiplier を予算から引く。 古い保存値には無い。 */
  budget?: { cost_multiplier: number };
  /** 人に向けた話し方 (departments.md §9.8)。 古い保存値には無い (= standard)。 */
  audience?: DepartmentAudience;
  /** 相談者の Discord ロール名と役職の対応 (tech-consultation.md §3.1)。 画面の項目は無く、 保存時はそのまま残す。 */
  consult_roles?: Array<{ role: string; folder: "engineer" | "planner" | "designer" | "sound" | "general" }>;
}

export type DepartmentAudience = "standard" | "non-engineer";

export interface Department {
  id: string;
  subsidiary_id: string | null;
  name: string;
  slug: string;
  description: string;
  settings: DepartmentSettings | null;
  settings_error: string | null;
  effective_output?: Record<DepartmentOutputItem, boolean> | null;
  rules_text: string;
  sort_order: number;
  use_case_id: string | null;
  is_default: boolean;
  discord_forum_id: string | null;
  archived: boolean;
  archived_at: number | null;
}

export interface DepartmentWrite {
  name?: string;
  slug?: string;
  description?: string;
  settings?: DepartmentSettings;
  rules_text?: string;
  sort_order?: number;
  use_case_id?: string | null;
  is_default?: boolean;
}

export type UseCaseFormatKey = "chores" | "qa" | "sparring" | "research-report" | "planning-adjustment";

export interface UseCaseFormat {
  key: UseCaseFormatKey;
  name: string;
  workMode: "edit" | "read-only";
  useRequesterProfile: boolean;
  intake: boolean;
  summary: string;
  preData: string;
}

export interface UseCaseWrite {
  name: string;
  slug: string;
  format: UseCaseFormatKey;
  summary: string;
  work_mode: "edit" | "read-only";
  pre_data: string;
  use_requester_profile: boolean;
  /** 事前ヒアリング (知りたいこと・技術レベル・役職・目的) を揃えてから回答する。 */
  intake_enabled: boolean;
}

export interface UseCase extends UseCaseWrite {
  id: string;
  format_name: string;
  archived: boolean;
  archived_at: number | null;
  updated_at: number;
}

export interface UseCaseCorrection {
  id: string;
  use_case_id: string;
  subsidiary_id: string | null;
  department_id: string | null;
  session_id: string | null;
  source: "discord" | "webui" | "api";
  question: string;
  correction: string;
  author: string;
  active: number;
  created_at: number;
}

export interface RequesterProfile {
  id: string;
  subsidiary_id: string | null;
  platform: "discord" | "slack";
  platform_user_id: string;
  display_name: string;
  skill_level: string;
  role_title: string;
  activities: string;
  notes: string;
  updated_at: number;
}

export interface RequesterProfileWrite {
  subsidiary_id: string | null;
  platform: "discord" | "slack";
  platform_user_id: string;
  display_name?: string;
  skill_level?: string;
  role_title?: string;
  activities?: string;
  notes?: string;
}

/** 個人の AI 予算の 1 人ぶん (spec/feature/personal-ai-budget.md §7)。 */
export interface PersonalBudgetPerson {
  id: string;
  subsidiary_id: string;
  platform: "discord" | "slack";
  platform_user_id: string;
  display_name: string;
  /** 月間分の上限の上書き。 null = 子会社の既定値。 */
  monthly_token_limit_override: number | null;
  period: string;
  /** 効いている月間分の上限。 0 = 上限なし。 */
  monthly_limit: number;
  monthly_used: number;
  monthly_remaining: number | null;
  reward_balance: number;
}

export interface PersonalBudgetPeoplePage {
  people: PersonalBudgetPerson[];
  total: number;
  limit: number;
  offset: number;
}

export interface PersonalBudgetLedgerEntry {
  id: string;
  entry_type: "grant" | "debit" | "revoke" | "manual";
  /** 報酬分の増減 (符号付き)。 */
  tokens: number;
  reward_kind: "bounty" | "tabula" | "manual" | null;
  source_ref: string | null;
  session_id: string | null;
  period: string | null;
  actor: string | null;
  reason: string | null;
  notify_state: "none" | "pending" | "delivered" | "failed";
  created_at: number;
  updated_at: number;
}

export interface PersonalBudgetLedgerPage {
  entries: PersonalBudgetLedgerEntry[];
  total: number;
  limit: number;
  offset: number;
}

export interface PersonalBudgetAdjustment {
  person_id?: string;
  subsidiary_id?: string;
  platform?: "discord" | "slack";
  platform_user_id?: string;
  tokens: number;
  reason: string;
}

/** 調整は断られた理由 (理由なし・減額できない等) を人へ見せるので、 応答の message を拾う。 */
/** 企画の書き込み。 拒否の理由 (error の code) をそのまま投げ、画面が文に直す。 */
async function sendBountyEvent(method: "POST" | "PATCH", path: string, body: unknown): Promise<{ event: BountyEvent }> {
  const r = await fetch(`${BASE}${path}`, { method, headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  const json = await r.json().catch(() => null) as { error?: unknown; event?: BountyEvent } | null;
  if (!r.ok || !json?.event) throw new Error(typeof json?.error === "string" ? json.error : `${r.status} ${path}`);
  return { event: json.event };
}

async function postPersonalBudgetAdjustment(body: PersonalBudgetAdjustment): Promise<{ person_id: string; reward_balance: number }> {
  const r = await sendWithAdminToken((adminHeaders) => fetch(`${BASE}/v1/personal-budget/adjustments`, {
    method: "POST",
    headers: { "content-type": "application/json", ...adminHeaders },
    body: JSON.stringify(body),
  }));
  const json = await r.json().catch(() => null) as { message?: unknown; error?: unknown; person_id?: string; reward_balance?: number } | null;
  if (!r.ok) {
    const detail = typeof json?.message === "string" ? json.message : typeof json?.error === "string" ? json.error : "";
    throw new Error(detail || `${r.status} /v1/personal-budget/adjustments`);
  }
  return { person_id: json?.person_id ?? "", reward_balance: json?.reward_balance ?? 0 };
}

export interface Team {
  id: string;
  subsidiary_id: string | null;
  name: string;
  slug: string;
  settings: TeamSettings;
  rules_text: string;
  repos: string[];
  metrics?: TeamMetrics;
  suspended?: boolean;
}

export interface TeamCostSeries {
  team_id: string;
  bucketSec: number;
  points: Array<{ ts: number; cost_tokens: number }>;
}

// ─── Director case 一覧 (/v1/director/cases) — kanban 用 read model ────────
export type DirectorStepStatus = "pending" | "active" | "blocked" | "completed" | "cancelled";
export type DirectorBlockedReason =
  | "run-missing"
  | "run-failed"
  | "human-decision"
  | "internal-note"
  | "not-recorded";

export interface DirectorCaseSummary {
  case: {
    id: string;
    title: string;
    goal: string;
    project: string;
    session_id: string | null;
    team_id: string | null;
    created_at: number;
    updated_at: number;
  };
  steps: Array<{
    id: string;
    sequence: number;
    kind: string;
    title: string;
    status: DirectorStepStatus;
    /** blocked の安全な分類。内部 handoff note の生文は一覧へ公開しない。 */
    blocked_reason: DirectorBlockedReason | null;
  }>;
}

export type HarnessAuditEvent = "inject" | "gate" | "block" | "start_prompt" | "override";
export type HarnessAuditDecision = "allow" | "deny" | "warn";

/** ローカルセッションのハーネス強制ゲート 監査ログ 1 行 (created_at は ms = Date.now())。 */
export interface HarnessAuditRow {
  id: string;
  session_id: string;
  project: string;
  hook: string;
  event: HarnessAuditEvent;
  tool: string;
  action: string;
  repo: string;
  rule: string;
  decision: HarnessAuditDecision;
  reason: string;
  detail_json: string;
  ms: number;
  created_at: number;
}

export interface HarnessAuditResponse {
  audit: HarnessAuditRow[];
  summary: Array<{ decision: HarnessAuditDecision; count: number }>;
}

/** 子会社が所有する delegation 複製 (cwd / project を内包)。 */
export interface SubsidiaryDelegation {
  call_name: string;
  is_default: boolean;
  title: string;
  description: string;
  target_provider: SpawnProvider;
  model: string | null;
  prompt_template: string;
  input_schema: DelegationInputSchemaItem[];
  default_cwd: string | null;
  project: string | null;
  emoji: string;
  created_at: number;
  updated_at: number;
}

/** 1 つの delegation を持ち運ぶ可搬 JSON (コピー/貼付)。 */
export interface PortableDelegation {
  kind?: string;
  version?: number;
  call_name?: string;
  title?: string;
  description?: string;
  target_provider: SpawnProvider;
  model?: string | null;
  prompt_template?: string;
  input_schema?: DelegationInputSchemaItem[];
  default_cwd?: string | null;
  project?: string | null;
  emoji?: string;
  sort_order?: number;
}
export interface SubsidiaryLock {
  id: number;
  subsidiary_id: string;
  platform: string;
  platform_user_id: string;
  user_label: string;
  reason: string;
  locked_at: number;
}
export interface SubsidiaryRequest {
  id: string;
  platform: string;
  platform_user_id: string;
  user_label: string;
  instruction: string;
  decision: "allow" | "deny";
  reason: string;
  violations_json: string;
  matched_call_name: string | null;
  locked: number;
  run_id: string | null;
  created_at: number;
}
/** subsidiary = 別サーバへ出張 (専用 Bot) / desk = 本社サーバ内の軽量窓口 (Bot 無し)。 */
export type SubsidiaryMode = "subsidiary" | "desk";

export interface ServiceStatusSelection { sites: string[]; services: string[] }
export interface ServiceStatusCandidates {
  sites: Array<{ id: string; name: string }>;
  services: Array<{ key: string; siteId: string; siteName: string; code: string; name: string }>;
}
export interface SubsidiarySummary {
  id: string;
  name: string;
  display_name: string;
  description: string;
  platform: "discord" | "slack";
  mode: SubsidiaryMode;
  enabled: boolean;
  guild_id: string | null;
  application_id: string | null;
  channel_id: string | null;
  guard_model: string;
  guard_scope: string;
  home_cwd: string | null;
  daily_token_budget: number;
  /** 個人の月間分の既定値 (0 = 上限なし)。 */
  personal_monthly_token_budget?: number;
  /** 同時セッション上限 (0 = 上限なし)。 */
  max_sessions: number;
  /** 子会社ごとのデプロイ反映通知先 (GET /v1/subsidiaries/:id が同梱、一覧では省略されることがある)。 */
  deploy_notify?: Array<{ kind: "discord" | "slack" | "subsidiary-channel"; target: string; enabled: boolean }>;
  /** 通知対象 project (デプロイ / リリース通知の配送判定にだけ使う。関係 project とは別)。 */
  deploy_notify_projects?: string[];
  default_team_id: string | null;
  /** この子会社の Test forum に載せる PR の範囲 (project 名 = repo 名)。 空 = 掲載なし。 */
  projects: string[];
  bot_token_set: boolean;
  app_token_set: boolean;
  running: boolean;
  usage_today_tokens?: number;
  budget_blocked?: boolean;
  delegations?: SubsidiaryDelegation[];
  lock_count?: number;
  /** 直近 24h にガードが処理した依頼の decision 別件数 (一覧 GET のみ)。 */
  requests_24h?: { allow: number; deny: number };
}
export interface SubsidiaryInput {
  name?: string;
  display_name?: string;
  description?: string;
  platform?: "discord" | "slack";
  mode?: SubsidiaryMode;
  enabled?: boolean;
  guild_id?: string | null;
  application_id?: string | null;
  channel_id?: string | null;
  bot_token?: string | null;
  app_token?: string | null;
  guard_model?: string;
  guard_scope?: string;
  daily_token_budget?: number;
  personal_monthly_token_budget?: number;
  max_sessions?: number;
  default_team_id?: string | null;
  /** 丸ごと置換。 省略 = 据え置き、 [] = 未設定 (掲載なし) に戻す。 */
  projects?: string[];
}

export function fmtTs(ts: number): string {
  const d = new Date(ts * 1000);
  return d.toLocaleString("ja-JP", { hour12: false });
}

export function fmtDuration(sec: number): string {
  const h = Math.floor(sec / 3600);
  const m = Math.floor((sec % 3600) / 60);
  const s = sec % 60;
  return `${h ? `${h}h` : ""}${m}m${s}s`;
}

export function statusBadge(status: SessionRow["status"]): string {
  switch (status) {
    case "active":    return "bg-ok/20 text-ok";
    case "lost":      return "bg-warn/20 text-warn";
    case "abandoned": return "bg-danger/20 text-danger";
    case "ended":     return "bg-subtle/20 text-subtle";
  }
}

/** プロジェクト別通知設定の子会社範囲。 */
export type NotificationSubsidiaryScope = "none" | "operating" | "all" | "selected";

/** 保存時に送るプロジェクト別通知設定 (デプロイ / リリースで独立)。 */
export interface ProjectNotificationPreferenceInput {
  enabled: boolean;
  hq: boolean;
  subsidiary_scope: NotificationSubsidiaryScope;
  subsidiary_ids: string[];
}

/** 一覧で返るプロジェクト別通知設定。 configured=false は未設定 (現行の配送規則)。 */
export interface ProjectNotificationPreference extends ProjectNotificationPreferenceInput {
  configured: boolean;
}

/** 管理 UI 用 project registry の 1 行 (GET /v1/project-codes/admin)。 */
export interface ProjectCodeAdminEntry {
  code: string;
  project: string;
  repo_path: string;
  repo_origin: string | null;
  /** ドメインレビュー (Discord へのドメイン情報投稿) の対象か。 */
  domain_review: boolean;
  ddd_enabled: boolean;
  contract_enabled: boolean;
  tests_required: boolean;
  ontime_tests_required: boolean;
  conflux_flow: boolean;
  deploy_notify: Array<{ kind: "discord" | "slack" | "cc-channel"; target: string }>;
  deploy_notification: ProjectNotificationPreference;
  release_notification: ProjectNotificationPreference;
  revisor_workflow: "revisor" | "github" | null;
  added_by: string;
  updated_at: number;
  teams: Array<{ id: string; name: string }>;
  subsidiaries: Array<{ id: string; name: string }>;
  revisor: { registered: boolean; workflow: "revisor" | "github" | null } | null;
  /** GitHub Issue ワークフロー (Cc ラベル起点の修正 → PR) の opt-in。 */
  github_issue_workflow: boolean;
  /** パブリックイシュー (Actio の認証なしの公開面) に出すか (bug-bounty.md §8)。 */
  public_issues?: boolean;
}

/** バグバウンティの一覧の 1 行 (原文なし)。 */
export interface BountyReportSummary {
  id: string;
  status: string;
  project: string | null;
  company: string | null;
  severity: string | null;
  verdict: string | null;
  reporter: string;
  recipient: string | null;
  actio_task_ref: string | null;
  actio_task_error: string | null;
  fix_pr: string | null;
  deployed_at: number | null;
  received_at: number;
  public_title: string | null;
  needs_attention: string | null;
  /** 受付時に紐付いた企画 (bug-bounty.md §18.2)。 企画外は null。 */
  event_id?: string | null;
}

/** バウンティ企画 (bug-bounty.md §0 §18)。 */
export interface BountyEvent {
  id: string;
  title: string;
  starts_at: number;
  ends_at: number;
  projects: string[];
  channels: Array<"discord" | "session" | "cocoiru">;
  guidance: string;
  reward_override: Partial<Record<"s1" | "s2" | "s3" | "s4", number>> | null;
  ended_early_at: number | null;
  ended_by: string | null;
  created_by: string;
  created_at: number;
  updated_at: number;
  phase: "scheduled" | "open" | "ended";
}

export type BountyEventInput = Pick<BountyEvent, "title" | "starts_at" | "ends_at" | "projects" | "channels" | "guidance" | "reward_override">;

export interface BountyReportsPage {
  reports: BountyReportSummary[];
  total: number;
  limit: number;
  offset: number;
  hotfix_daily_limit: number;
}

export interface BountyReportEvent {
  id: number;
  kind: string;
  from_value: string | null;
  to_value: string | null;
  actor_kind: "ai" | "human" | "system";
  actor_id: string | null;
  created_at: number;
}

/** バグバウンティの詳細 (原文・仕分けの根拠・履歴を含む。管理面だけ)。 */
export interface BountyReportDetail extends BountyReportSummary {
  what_happened: string;
  repro_steps: string;
  intake_platform: string;
  verdict_reason: string | null;
  sensitive: boolean;
  self_inflicted: boolean | null;
  hotfix_eligible: boolean | null;
  duplicate_of: string | null;
  public_summary: string | null;
  deploy: { code: string | null; hash: string | null; evidence: string | null; closed_by: string | null };
  triage: { run_id: string | null; failures: number; escalated_at: number | null; triaged_at: number | null };
  appeal: { requested_at: number | null; reason: string | null; decided_at: number | null };
  hotfix: { run_id: string | null; started_at: number | null };
  reward: { state: string | null; tokens: number | null; note: string | null };
  events: BountyReportEvent[];
}

export interface BountyJudgementChange {
  verdict?: "accepted" | "duplicate" | "rejected" | "needs_info";
  severity?: "s1" | "s2" | "s3" | "s4" | null;
  self_inflicted?: boolean;
  duplicate_of?: string | null;
  reason: string;
}

export type LineChannelSecretField = "channel_secret" | "channel_access_token";

/** LINE の共用チャネル。 秘密値は設定済みかどうかだけが返る。 */
export interface LineWebhookChannel {
  name: string;
  /** `/hooks/line/<name>` (公開ホストの後ろに付ける経路)。 */
  webhook_path: string;
  services: string[];
  channel_secret_set: boolean;
  channel_access_token_set: boolean;
}

/** LINE webhook のサービス。 中継トークン・push トークンは設定済みかどうかだけが返る。 */
export interface LineWebhookService {
  name: string;
  channel: string;
  enabled: boolean;
  keywords: string[];
  relay_token_set: boolean;
  push_token_set: boolean;
  /** サービスから LINE のトークへ送る口 (`/hooks/line/<channel>/push/<name>`) を開けているか。 */
  push_enabled: boolean;
}

/** トークごとの紐付け。 トーク ID は先頭数文字だけ。 */
export interface LineTalkLink {
  id: number;
  channel: string;
  talk_kind: "group" | "room" | "user" | "unknown";
  talk_id_prefix: string;
  service: string;
  is_default: boolean;
  linked_at: number;
}

/** Discord チャット中継の target ごとの状態。 中継トークンの値そのものは返らない。 */
export interface DiscordChatRelayTargetSecrets {
  name: string;
  enabled: boolean;
  channel_ids: string[];
  relay_token_set: boolean;
}

export interface GithubIssueWorkflowStatus {
  webhook_secret_set: boolean;
  webhook_secret_error: string | null;
  label: string;
  trusted_actors: string[];
  base_branch: string;
  fix_call_name: string;
  poll_interval_min: number;
  projects: Array<{
    code: string;
    project: string;
    repo_origin: string | null;
    /** そのリポジトリ専用の webhook secret が入っているか (値は返らない)。 */
    webhook_secret_set: boolean;
  }>;
  /** Issue にラベルを付けた / 起票した login の観測名簿 (権限そのものではない)。 */
  actors: GithubIssueActor[];
}

/** @implements spec/feature/github-issue-workflow.md — 信頼実行者 */
export interface GithubIssueActor {
  login: string;
  display_login: string;
  last_kind: "labeler" | "author";
  last_repo: string;
  last_issue_number: number;
  seen_count: number;
  first_seen_at: number;
  last_seen_at: number;
  /** 現時点で github.trusted_actors に載っているか。 */
  trusted: boolean;
}

export interface GithubIssueRun {
  id: string;
  repo_origin: string;
  issue_number: number;
  /** 起票者とラベル付与者。 承認の判断材料。 */
  actor?: string;
  issue_author?: string;
  issue_title: string;
  issue_url: string;
  status: string;
  branch: string;
  local_pr_id: string | null;
  github_pr_url: string | null;
  detail: string | null;
  updated_at: number;
}

export interface ProjectCodesAdminResult {
  entries: ProjectCodeAdminEntry[];
  teams: Array<{ id: string; name: string }>;
  /** 登録済み子会社。 通知設定の個別選択に使い、秘密は含まない。 */
  subsidiaries: Array<{ id: string; name: string; enabled: boolean }>;
  revisor_available: boolean;
}
