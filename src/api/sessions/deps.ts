import type { OpenBountyEventNotice } from "../../shared/bounty-event-notice.js";
import type { DepartmentStartupInject } from "../../departments/settings.js";
import type { SessionsRepo } from "../../db/sessions-repo.js";
import type { HarnessAuditRepo } from "../../db/harness-audit-repo.js";
import type { TasksRepo } from "../../db/tasks-repo.js";
import type { EscalationRepo } from "../../db/escalation-repo.js";
import type { ChatRepo } from "../../db/chat-repo.js";
import type { ConcordiaConfig } from "../../shared/config.js";
import type { ProcessManager } from "../../processes/manager.js";
import type { SessionTaskRecordsRepo } from "../../db/session-task-records-repo.js";
import type { TranscriptLogsRepo } from "../../db/transcript-logs-repo.js";
import type { DelegationRepo } from "../../db/delegation-repo.js";
import type { ControlJobsRepo } from "../../db/control-jobs-repo.js";
import type { SessionMessagesRepo } from "../../db/session-messages-repo.js";
import type { SessionMessageReadsRepo } from "../../db/session-message-reads-repo.js";
import type { ConcordiaEvent } from "../../events.js";
import type { ProjectCodesRepo } from "../../db/project-codes-repo.js";
import type { MajorInjectResolver } from "../../control/major-inject-resolver.js";
import type { TaskStore } from "../../taskflow/store.js";
import type { ContextLinks } from "../../control/inject-context-links.js";
import type { Awaitable } from "../../shared/awaitable.js";

export type ChannelDirectoryMetaKind = "chitchat" | "consultation" | "houkoku" | "system" | "genius";

export interface ChannelDirectorySessionChannel {
  channel_id: string;
  status: string;
}

export interface ChannelDirectoryQuestionOption {
  label: string;
  description?: string;
}

export interface ChannelDirectoryQuestionRow {
  kind?: "question" | "plan_approval";
  provider_request_id?: string | null;
  closed_at?: number | null;
  id: number;
  session_id: string;
  question: string;
  options: ChannelDirectoryQuestionOption[];
  answered_at: number | null;
  /** 回答済みなら確定した選択肢 index (自由文は null)。 */
  answer_index: number | null;
  /** 回答済みなら確定した回答本文。 */
  answer_text: string | null;
  /** 委託子の質問を一次受けした親。 非 null = 人間へはまだ配信していない。 */
  parent_session_id: string | null;
  /** 人間へ上げた時刻。 null = まだ親だけが持っている。 */
  escalated_at: number | null;
  /** 複数選択の質問か。 エスカレーション時に元の回答形式を保つのに要る。 */
  multi_select: boolean;
  ts: number;
}

export interface ChannelDirectory {
  findSessionChannel(sessionId: string): Promise<ChannelDirectorySessionChannel | null>;
  listMetaChannels(): Record<ChannelDirectoryMetaKind, string | null>;
  insert(input: {
    kind?: "question" | "plan_approval";
    providerRequestId?: string;
    session_id: string;
    question: string;
    human_action?: string;
    options: Array<ChannelDirectoryQuestionOption | string>;
    multiSelect?: boolean;
    /** 委託子の質問なら親 (委託元) の session id。 人間へは配信しない印。 */
    parentSessionId?: string | null;
  }): Promise<ChannelDirectoryQuestionRow>;
  /** 親が裁けない質問を人間へ上げる。 未回答かつ未エスカレーションのときだけ true。 */
  markEscalated(id: number): Promise<boolean>;
  /** 親へ預けたまま放置されている質問 (未回答 / 未エスカレーション)。 */
  listStaleParentRelayed(olderThanTs: number, limit: number): Promise<ChannelDirectoryQuestionRow[]>;
  findById(id: number): Promise<ChannelDirectoryQuestionRow | null>;
  findByProviderRequest(sessionId: string, requestId: string): Promise<ChannelDirectoryQuestionRow | null>;
  findUnansweredByQuestion(sessionId: string, question: string): Promise<ChannelDirectoryQuestionRow | null>;
  findRecentlyAnsweredByQuestion(sessionId: string, question: string, sinceTs: number): Promise<ChannelDirectoryQuestionRow | null>;
  markAnswered(id: number, answerIndex: number, answerText: string): Promise<void>;
  markAnsweredMulti(id: number, answerIndices: number[], answerText: string): Promise<void>;
  markAnsweredOther(id: number, answerText: string): Promise<void>;
  markResolvedLocally(id: number): Promise<void>;
}

export interface SessionsApiDeps {
  /**
   * 注入の指示者の判定に使う、 持ち主の判定器 (owner-principal.ts)。 未注入なら chat の発言者は
   * すべて other として記録する (spec/feature/conversation-hold.md §指示者の記録)。
   */
  inputAuthority?: import("../../staff/owner-principal.js").InputAuthorityResolver;
  /**
   * 管理トークン (T5)。起動を伴う操作 (fork・引継ぎ) で、持ち主の WebUI の操作かを確かめる
   * (spec/feature/personal-contract-auto-stop.md)。未設定なら誰の要求も持ち主の操作とみなさない。
   */
  adminActorToken?: string | null;
  /**
   * 内部トークン (src/shared/internal-actor-token.ts)。行為者 (押した人・回答者) と `discord:` / `slack:` の出所、
   * プロセス内の出所は、これを付けた要求 (Bot の adapter・chat-worker) からだけ受ける。未設定なら受けない。
   */
  internalActorToken?: string | null;
  /**
   * ウィジェット呼び出し元トークン (src/shared/widget-caller-token.ts)。`source="owner-widget"` の
   * inject を受け付けるためだけに検証する。未設定なら受けない。
   */
  widgetCallerToken?: string | null;
  /**
   * 本人の印トークン (src/shared/owner-stamp-token.ts)。直接端末セッションの登録 (`POST /v1/sessions`) で
   * `x-concordia-owner-stamp` を検証し、`launch_origin="self"` と `owner_stamp_verified=true` を焼く。
   * 未設定なら端末印をすべて拒否する。
   */
  ownerStampToken?: string | null;
  /**
   * inject を受け取れる WebSocket が今あるか。 注入されていれば、 受け手のいない
   * Lictor セッションへの inject を 409 session_not_connected で返す
   * (inject-receiver-policy.ts)。 未注入なら判定しない。
   */
  injectReceivers?: { has: (sessionId: string) => boolean };
  consultationSafety?: Pick<import("../../consultation/safety-service.js").ConsultationSafetyService, "check">;
  isPrivateConsultation?: (sessionId: string) => Awaitable<boolean>;
  syncInstructionFragments?: (input: Parameters<typeof import("../../work/instruction-fragments.js").syncInstructionFragments>[1]) => Promise<import("../../work/instruction-fragments.js").FragmentSyncResult>;
  resolveContextLinks?: (repoPath: string, repoOrigin: string | null) => Promise<ContextLinks>;
  /** 開催中のバウンティ企画 (起動案内に 1 行ずつ添える、bug-bounty.md §18.5)。 未注入なら企画なし。 */
  openBountyEvents?: () => Awaitable<OpenBountyEventNotice[]>;
  taskStore?: () => TaskStore;
  majorInject?: MajorInjectResolver;
  resolveProjectStartupWorkflow?: (repoPath: string, repoOrigin: string | null) => Promise<import("../../control/project-startup-workflow.js").ProjectStartupWorkflow>;
  repo: SessionsRepo;
  tasks: TasksRepo;
  /** エスカレーションモードの状態 + 監査 (spec/feature/escalation-mode.md)。 */
  escalations: EscalationRepo;
  chat: ChatRepo;
  config: ConcordiaConfig;
  processManager: ProcessManager;
  sessionTaskRecords: SessionTaskRecordsRepo;
  transcriptLogs: TranscriptLogsRepo;
  delegation?: DelegationRepo;
  controlJobs: ControlJobsRepo;
  channelDirectory: ChannelDirectory;
  /** spawn で紐付いた Memoria タスクを正常終了時に完了させる口 (spec/feature/teams.md §2)。 */
  memoria?: { completeTask?(id: number): Promise<void> };
  sessionMessages: SessionMessagesRepo;
  sessionMessageReads: SessionMessageReadsRepo;
  projectSessionEvent: (event: ConcordiaEvent) => void | Promise<void>;
  /** Cc 所有の project-code 正本。未注入時は空 registry として扱う。 */
  projectCodes?: ProjectCodesRepo;
  /** thinking frame を Concordia の表示・中継面へ流すか。未注入時は OFF。 部署の出力方針で上書きされる。 */
  isThinkingEnabled?: (sessionId: string) => Awaitable<boolean>;
  resolveWorkspaceRoots?: () => string[];
  /** 宣言済み作業対象の外へ repo_path / branch を移す cwd 由来更新の判定 I/O。 未注入はローカル checkout を読む。 */
  declaredTargetIo?: import("../../control/session-working-repo.js").DeclaredTargetIo;
  /** prompt event の人の指示を 1 行タイトルへ要約する口 (SPEC-SESSION-PROMPT-TITLE)。 未注入なら決定的タイトルのみ。 */
  summarizePromptTitle?: import("./prompt-title-summarizer.js").PromptTitleSummarizer;
  resolveCcWorkflowEnabled?: () => boolean;
  /** 部署の起動時の注入方針 (departments.md §9.5)。 未注入・部署なしは全部送る。 */
  departmentStartupInject?: (departmentId: string) => Awaitable<DepartmentStartupInject>;
  /** 実行中セッションへの model/effort 反映。 未注入なら Lictor へ直接切替を送る (runtime-switch)。 */
  applyModelEffort?: import("../../contract/runtime-apply.js").ApplyModelEffortFn;
  /** session-end ??????????????????????????????????????? (??????*/
  harnessAudit?: HarnessAuditRepo;
  /** relictor / handover のユースケース。 未注入なら route が既定配線で組む (自動引き継ぎ監視と共有するため注入する)。 */
  succession?: import("../../control/succession/session-succession-service.js").SessionSuccessionService;
  /** 起動時の依頼文の配送監視 (spec/feature/launch-brief-delivery.md §2)。 未注入なら router が既定配線で組む。 */
  launchBrief?: import("../../control/launch-brief/delivery-watch.js").LaunchBriefWatch;
  /** リポ担当エージェント (spec/feature/session-auto-succession.md §3)。 未注入なら repo-brief 捕捉・子の結合をしない。 */
  repoAgents?: import("../../control/succession/repo-agent-service.js").RepoAgentService;
  /** 本人の券 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。 起動セッション ID を券へ記録する。 */
  ownerTickets?: Pick<import("../../personal-contract/owner-ticket-service.js").OwnerTicketService, "recordLaunchedSession">;
  /** 起動の提案 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。 起動セッション ID を提案へ紐付ける。 */
  launchProposals?: Pick<import("../../launch-proposals/service.js").LaunchProposalsService, "recordLaunchedSession">;
}
