// Slack platform 実装（ChatPlatform）。Socket Mode で接続し（Concordia は
// loopback-only で inbound URL を持てないため Events API ではなく Socket Mode）、
// eventBus を購読してセッション出力を Slack に中継、Slack 側の入力を Concordia
// HTTP API に戻す。Hub + public Bot-only session-per-channel 方式。
// spec/feature/slack-platform.md が正本。

import type { Database } from "better-sqlite3";
import { WebClient } from "@slack/web-api";
import { SocketModeClient } from "@slack/socket-mode";
import { articleChannelOwner } from "../knowledge-flow/slack-receipt.js";
import { createAutoArticleInbox, createRequestedArticleInbox } from "../knowledge-flow/article-triggers.js";
import { isSlackKnowledgeReaction, receiveSlackKnowledgeReaction } from "./knowledge-reaction.js";
import { watchedChannels } from "../knowledge-flow/watched-channels.js";
import { KNOWLEDGE_SEARCH_FUNCTION_ID, knowledgeSearchSlack, type KnowledgeSearchSlackClient } from "../knowledge-search/slack-adapter.js";
import { httpTrialSpawner } from "../knowledge-search/trial-spawn-http.js";
import { initializeLedger } from "../knowledge-flow/article-ledger.js";
import { startThreadDelivery } from "../knowledge-flow/thread-delivery.js";
import type { SlackConfigRepo } from "../db/slack-config-repo.js";
import { upsertCostCanvas, type CostCanvasClient } from "./cost-canvas.js";
import type { ConcordiaEvent } from "../events.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";
import { formatAuthorName } from "../platform/formatter.js";
import { reportError, looksLikeFailure } from "../errors.js";
import type { ChatPlatform } from "../platform/chat-platform.js";
import { stopLifecycle } from "../platform/lifecycle.js";
import { slackAnsweredLabel } from "../platform/question-answered-display.js";
import type { ChatReadModel, WorkflowTargetSnapshot } from "../platform/chat-read-model.js";
import { WorkingIndicator } from "../platform/working-indicator.js";
import { classifyReactionIngress } from "../platform/reaction-ingress.js";
import { makeSlackSessionChannelsRepo } from "./session-channels-repo.js";
import {
  SlackSessionChannelProvisioner,
  type SlackSessionChannelDescription,
  type SlackSessionProvisioningClient,
} from "./session-channel-provisioner.js";
import { SlackSessionArchiveLifecycle, type SlackArchiveClient } from "./session-channel-archive.js";
import { SlackSessionStarterInviter, type SlackInviteClient } from "./session-starter-invite.js";
import { SlackAlwaysInviter } from "./session-member-invite.js";
import type { SlackMemberMapEntry } from "./member-map.js";
import { parseRequesterSource, type Requester } from "../control/requester.js";
import { SessionsCanvasController, type SessionsCanvasClient } from "./sessions-canvas.js";
import { routeSlackChannelMessage } from "./session-channel-routing.js";
import { makeSlackMessageMapRepo } from "./message-map-repo.js";
import { readSlackEnv, slackEnvReady, type SlackEnv } from "./types.js";
import { wrapTablesInCode } from "../shared/message-blocks.js";
import { renderOperationalClaimMessage } from "../platform/operational-claim.js";
import {
  buildQuestionBlocks,
  buildSessionBotUsername,
  parseAnswerActionId,
  sanitizeSlackMentions,
  truncateForSlack,
  renderSessionCard,
  slackReactionToUnicode,
  deriveTitleFromPost,
  parseOtherAnswerActionId,
  type SessionCardState,
} from "./render.js";
import {
  forwardSlackLaunchRequest,
  invokeDelegation,
  isSlackLaunchAuthorized,
  listDelegationTemplates,
  runSlackSlash,
  spawnSession,
  subFromCoCommand,
  type SlashDeps,
} from "./slash.js";
import {
  buildDelegationModalView,
  parseDelegationModalSubmit,
  parseDelegationSelectAction,
  reconcileDelegationArgs,
  DELEGATION_MODAL_CALLBACK_ID,
  PROMPT_BLOCK,
} from "./delegation-modal.js";
import { type RwfRunOptions, type RwfRunResult, type WorkflowAction } from "../platform/reaction-workflow.js";
import { suspendedReactionHeadless } from "../platform/reaction-workflow-headless-gate.js";
import type { RwfPrOperations } from "../platform/reaction-workflow-pr.js";
import { getRwf } from "../platform/reaction-workflow-loader.js";
import { buildSlackSessionTopic } from "./projection.js";
import { uploadSlackAttachments } from "./chat-attachments.js";
import {
  relaySessionMessageToSlack,
  shouldRelaySlackSessionChat,
  type SlackSessionMessageClient,
  type SlackSessionMessageDeps,
} from "./session-message-egress.js";
import { makeSessionMessageDeliveryRepo } from "../db/session-message-delivery-repo.js";
import type { RelayOutputPolicy } from "../platform/relay-output-filter.js";
import { listWorkdirOptions, readSlackInputValue } from "./modal.js";
import { injectToSession, postChat } from "./router.js";
import { createSlackInjectAck } from "./inject-ack-reaction.js";
import { createSlackConversationHold } from "./conversation-hold.js";
import { withAiDisplayTag } from "../shared/ai-disclosure.js";
import { createHeldInputStore, HELD_INPUT_SWEEP_INTERVAL_MS } from "../conversation-hold/held-input-store.js";
import { parseInjectSource } from "../shared/inject-source.js";
import { deliverOwnerRequestNotice, type OwnerRequestNotice } from "../staff/owner-request-notice.js";

const slackLog = createChildLogger("slack");
const QUESTION_OTHER_MODAL_CALLBACK_ID = "concordia_question_other";
const QUESTION_OTHER_BLOCK = "question_other_block";
const QUESTION_OTHER_ACTION = "question_other_text";
/** AI の質問への回答を持ち主以外が試したときの返事。 */
const QUESTION_OWNER_ONLY = "AI の質問にはこの Cc の持ち主だけが回答できます。";
const log = {
  info: (m: string) => slackLog.info(m),
  warn: (m: string) => {
    slackLog.warn(m);
    if (looksLikeFailure(m)) reportError("slack", m);
  },
  error: (m: string) => {
    slackLog.error(m);
    reportError("slack", m);
  },
};

export interface SlackBotDeps {
  db: Database;
  readModel: ChatReadModel;
  /** cost Canvas の canvas_id 永続化に使う key/value repo (slack_config)。 */
  slackConfigRepo: SlackConfigRepo;
  concordiaUrl: string;
  /** test 用に env を直接差し替えるための injection（最優先）。 */
  env?: SlackEnv;
  /**
   * サービス内設定 (DB + env フォールバック) からの実効設定リゾルバ。
   * start のたびに呼ぶので、 設定変更後に restart すれば新しい値で再接続される。
   * 未指定なら env のみ (readSlackEnv)。
   */
  resolveConfig?: () => SlackEnv;
  /** リアクションワークフロー (👍 → 実装着手 等) の Memoria 解決用ワークスペースルート。 */
  workspaceRoot?: string;
  /** 設定 GUI (AdminState) で上書き可能な workspaceRoot を bot start 時に live 解決する。 */
  resolveWorkspaceRoot?: () => string;
  /** 複数ワークスペースルートを bot start 時に live 解決する (Memoria は実在ルートを採用)。 */
  resolveWorkspaceRoots?: () => string[];
  /** Unit/integration test boundary for the persisted emoji-to-skill mapping. */
  customWorkflowsPath?: string;
  /** リアクションワークフローの安全弁の既定値 (env 由来)。 resolve 未指定時のフォールバック。 */
  reactionWorkflowEnabled?: boolean;
  /** 安全弁を bot 稼働中に live 評価する (設定 GUI トグルを再起動なしで反映)。 */
  resolveReactionWorkflowEnabled?: () => boolean;
  /** ユーザ設定の 絵文字→アクション 上書き写像を live 解決する。 */
  resolveReactionMappings?: () => Record<string, WorkflowAction>;
  /** アクション別ポリシー (子会社可否/要求権限) の live 解決。 Slack は常に本社扱い。 */
  resolveReactionActionPolicies?: () => import("../platform/reaction-workflow-capability.js").WorkflowActionPolicies;
  /**
   * スキルカタログ (`.claude/skills` / `.claude/commands`) の参照口。 RWF の
   * 「絵文字 → スキル」エントリが headless 実行で SKILL.md 本文を渡すのに使う。
   */
  skillCatalog?: import("../platform/reaction-workflow.js").RwfSkillCatalogPort;
  /**
   * `project_codes.domain_review` の解決 (🪬 の OFF 判定)。 "unknown" は判定不能。
   */
  resolveDomainReviewEnabled?: (repoPath: string | null) => boolean | "unknown";
  /**
   * リアクションワークフローの発火可否。 発火自体は誰でも可 (`reaction_workflow` =
   * ヒラ社員) なので実質は素通しゲート。 実行可否は下の `hasStaffCapability` が決める。
   */
  isReactionWorkflowUserAllowed?: (userId: string) => boolean;
  /** 📚 で記事を取り込めるか (knowledge_intake)。 未注入は deny。 */
  isKnowledgeIntakeUserAllowed?: (userId: string) => boolean;
  /**
   * リアクションワークフローの各アクションが要求する権限の判定。 リアクション自体は
   * 誰でも押せるので、 発火可否ではなく「指示の内容が実行できるか」を見る。
   */
  hasStaffCapability?: (userId: string, capability: import("../staff/roles.js").StaffCapability) => boolean;
  /** spawn は Cc の持ち主だけ (未注入は deny)。 */
  isLaunchUserAllowed?: (userId: string) => boolean;
  /** end-session も持ち主だけ。 Discord `/end-session` と同じ capability。 */
  isSessionEndUserAllowed?: (userId: string) => boolean;
  /**
   * Slack ユーザーが Cc の持ち主か (env だけで決まる。 owner-principal.ts)。 AI の質問への回答に
   * 使う。 未注入なら誰も持ち主でない (fail-closed)。
   */
  isOwnerUser?: (userId: string) => boolean;
  /** 持ち主の Slack ユーザー ID。 持ち主でない人の依頼を DM で伝える宛先。 */
  ownerUserIds?: () => readonly string[];
  /**
   * 発言者が持ち主から見て誰か (owner / trusted / other)。 セッションへの発言を渡すか保留するかに使う。
   * 未注入なら全員 other (fail-closed)。 spec/feature/conversation-hold.md。
   */
  inputAuthority?: import("../staff/owner-principal.js").InputAuthorityResolver;
  /** セッションの契約の印 (personal / separate)。 未注入は personal。 */
  sessionAccount?: (sessionId: string) => import("../conversation-hold/hold-policy.js").SessionAccount;
  /** 保留中の入力の保存期間 (ミリ秒)。 未指定は 24 時間。 */
  heldInputTtlMs?: number;
  /** LLM に届く発言をした Slack ユーザを社員名簿へ記録する。 */
  recordStaffAccess?: (input: { userId: string; displayName?: string; profileName?: string }) => void;
  /**
   * 📋 list-local-prs / 📮 submit-pr / 🔀 merge-pr の実体 (Revisor local PR)。 Slack の名簿で役職を引く
   * インスタンスを渡す。 未注入なら PR 操作は実行せず理由を返す。
   */
  prOperations?: RwfPrOperations;
  runHeadless: (prompt: string, opts?: RwfRunOptions) => Promise<RwfRunResult>;
  /** 起動者招待用の Discord ID → Slack ID 対応表。 招待のたびに live 解決する。 未注入は空。 */
  resolveMemberMap?: () => SlackMemberMapEntry[];
  /** 全 session channel に招待する Slack ユーザ ID。 招待のたびに live 解決する。 未注入は空。 */
  resolveAlwaysInvite?: () => string[];
  /**
   * 部署の出力方針 (途中の発言・Cc の指令の転記、 departments.md §9.4)。 Discord と同じ解決を渡す。
   * 未注入なら全部流す。
   */
  relayOutputPolicy?: (sessionId: string) => RelayOutputPolicy;
  /** Slack のナレッジ検索 (spec/feature/slack-knowledge-search.md)。 未注入なら受け付けない。 */
  knowledgeSearch?: import("../knowledge-search/runtime.js").KnowledgeSearchRuntime;
  /** Unit/integration test boundary. Production constructs official Slack clients. */
  webClient?: WebClient;
  socketClient?: SocketModeClient;
}

/** 投稿テキストが `:name:` 形式の Slack 絵文字なら unicode に正規化。 それ以外はそのまま。 */
function slackEmojiTextToUnicode(t: string): string {
  const m = t.match(/^:([a-z0-9_+'-]+):$/i);
  if (m) return slackReactionToUnicode(m[1]) ?? t;
  return t;
}

export async function startSlackBot(deps: SlackBotDeps): Promise<ChatPlatform | null> {
  const env = deps.env ?? deps.resolveConfig?.() ?? readSlackEnv();
  if (!env.enabled) {
    log.info("CONCORDIA_SLACK_ENABLED != 1; skip");
    return null;
  }
  if (!slackEnvReady(env)) {
    log.warn("CONCORDIA_SLACK_{BOT_TOKEN,APP_TOKEN,CHANNEL_ID} のいずれかが未設定; skip");
    return null;
  }
  if (env.archiveDelayInvalid) {
    log.warn("CONCORDIA_SLACK_ARCHIVE_DELAY_MIN is invalid; using default 30 minutes");
  }
  const channelId = env.channelId!;
  const web = deps.webClient ?? new WebClient(env.botToken!);
  const socket = deps.socketClient ?? new SocketModeClient({ appToken: env.appToken! });
  const channels = makeSlackSessionChannelsRepo(deps.db);
  const messageMap = makeSlackMessageMapRepo(deps.db);

  // /co-spawn の作業ディレクトリ候補に使うワークスペースルート群を live 解決する。
  const resolveWorkspaceRoots = (): string[] => {
    const multi = deps.resolveWorkspaceRoots?.();
    if (multi && multi.length) return multi;
    const single = deps.resolveWorkspaceRoot?.() || deps.workspaceRoot;
    return single ? [single] : [];
  };
  /** AI の質問への回答は持ち主だけ。 */
  const isOwnerUser = (userId: string | undefined): boolean => !!userId && deps.isOwnerUser?.(userId) === true;
  /** 持ち主でない人の起動を、 持ち主への依頼として Slack の DM で伝える (届いたら true)。 */
  const notifyOwnerRequest = (notice: OwnerRequestNotice): Promise<boolean> => deliverOwnerRequestNotice({
    ownerIds: deps.ownerUserIds?.() ?? [],
    send: async (ownerId, text) => {
      await web.chat.postMessage({ channel: ownerId, text });
    },
    log,
  }, notice);
  /** 持ち主でない人が質問のボタンを押したとき、 押した人にだけ断りを返す。 */
  const postQuestionOwnerOnly = async (body: SlackInteractionBody): Promise<void> => {
    const channel = body.channel?.id;
    const user = body.user?.id;
    if (!channel || !user) return;
    try {
      await web.chat.postEphemeral({ channel, user, text: QUESTION_OWNER_ONLY });
    } catch (e) {
      log.warn(`question owner-only notice failed: ${(e as Error).message}`);
    }
  };
  const slashDepsFor = (actorUserId: string | undefined): SlashDeps => ({
    concordiaUrl: deps.concordiaUrl,
    actorUserId,
    isLaunchUserAllowed: deps.isLaunchUserAllowed,
    isSessionEndUserAllowed: deps.isSessionEndUserAllowed,
    notifyOwnerRequest,
  });

  // リアクションワークフロー (👍=実装着手 / 📝=タスク登録 等)。Discord と同じ
  // platform 非依存ランナーを流用。runner は常に構築し、 安全弁は handle() 内で live 評価
  // (設定 GUI トグルを bot 再起動なしで反映)。
  const reactionWorkflow = new (getRwf().ReactionWorkflowRunner)({
    // 別アカウントの専用設定フォルダ方式へ移すまで headless 実行は止める (reaction-workflow-headless-gate.ts)。
    runHeadless: suspendedReactionHeadless,
    emitInject: (sessionId, text, source, provenance) =>
      eventBus.emit({ type: "session.inject", target_session_id: sessionId, text, source, ...(provenance ? { provenance } : {}), ts: Math.floor(Date.now() / 1000) }),
    workspaceRoot: deps.resolveWorkspaceRoot?.() || deps.workspaceRoot || process.cwd(),
    workspaceRoots: deps.resolveWorkspaceRoots?.(),
    customWorkflowsPath: deps.customWorkflowsPath,
    enabled: deps.resolveReactionWorkflowEnabled ?? (() => deps.reactionWorkflowEnabled ?? false),
    customMappings: deps.resolveReactionMappings,
    // リアクションは誰でも押せるが、 中身が spawn / merge を要求するならここで役職を問う。
    hasCapability: deps.hasStaffCapability,
    // Slack は本社のみ (子会社 Bot は未配線) だが、権限上書きポリシーは共有する。
    resolveActionPolicies: deps.resolveReactionActionPolicies,
    // 「絵文字 → スキル」エントリ (設計 §10.2 C-9) の解決口。
    skills: deps.skillCatalog,
    domainReviewEnabled: deps.resolveDomainReviewEnabled,
    // 📋 list-local-prs / 📮 submit-pr / 🔀 merge-pr の実体 (Revisor local PR)。
    prOperations: deps.prOperations,
    log: { info: (m) => log.info(`reaction-workflow: ${m}`), warn: (m) => log.warn(`reaction-workflow: ${m}`) },
  });

  // 自分の bot user id（自分の投稿を ingress で拾わないため）。
  let botUserId: string | null = null;
  try {
    const auth = await web.auth.test();
    botUserId = (auth.user_id as string) ?? null;
  } catch (e) {
    log.warn(`auth.test failed: ${(e as Error).message}`);
  }
  const knowledgeSearchIngress = deps.knowledgeSearch
    ? knowledgeSearchSlack({
      runtime: deps.knowledgeSearch,
      client: web as unknown as KnowledgeSearchSlackClient,
      botUserId: () => botUserId,
      isLaunchAllowed: (userId) => isSlackLaunchAuthorized(slashDepsFor(userId)),
      spawner: httpTrialSpawner(deps.concordiaUrl),
      log,
    })
    : null;

  // ライブカードの状態を session 行から組む（同期・純粋寄り）。
  // ended の poem は呼び出し側 (renderEndedCard) が埋める。
  function buildSessionCard(sessionId: string, status: "active" | "ended", poem?: string | null): SessionCardState {
    return deps.readModel.getSessionCardState(sessionId, status, poem) ?? {
      who: formatAuthorName(null, null),
      emoji: null,
      provider: null,
      model: null,
      effortLevel: null,
      currentTask: null,
      shortId: sessionId.slice(0, 8),
      status,
      poem: poem ?? null,
    };
  }

  function describeSession(sessionId: string): SlackSessionChannelDescription {
    const state = buildSessionCard(sessionId, "active");
    const card = renderSessionCard(state);
    return {
      title: state.currentTask ?? null,
      topic: buildSlackSessionTopic(state),
      header: { text: card.text, blocks: card.blocks, username: buildSessionBotUsername(state) },
    };
  }

  const provisioner = new SlackSessionChannelProvisioner({
    repo: channels,
    client: web as unknown as SlackSessionProvisioningClient,
    describeSession,
    log,
  });

  const starterInviter = new SlackSessionStarterInviter({
    client: web as unknown as SlackInviteClient,
    resolveStarter: (sessionId) => deps.readModel.getSessionStarter?.(sessionId) ?? null,
    resolveMemberMap: () => deps.resolveMemberMap?.() ?? [],
    log,
  });

  const alwaysInviter = new SlackAlwaysInviter({
    client: web as unknown as SlackInviteClient,
    resolveMembers: () => deps.resolveAlwaysInvite?.() ?? [],
    log,
  });

  // 既存の session channel へ起動者と常時招待メンバーを招待する。 channel が無ければ何もしない。
  async function inviteSessionStarter(sessionId: string, hint: Requester | null = null): Promise<void> {
    const row = channels.findBySessionId(sessionId);
    if (!row) return;
    try {
      await starterInviter.invite(sessionId, row.channel_id, hint);
    } catch (e) {
      log.warn(`session starter invite: ${(e as Error).message}`);
    }
    try {
      await alwaysInviter.invite(sessionId, row.channel_id);
    } catch (e) {
      log.warn(`session always-invite: ${(e as Error).message}`);
    }
  }

  // session channel の先頭 header を現在の状態で再描画する。task / title 更新時に呼ぶ。
  async function renderHeaderCard(sessionId: string, status: "active" | "ended" = "active", poem?: string | null): Promise<void> {
    const row = channels.findBySessionId(sessionId);
    if (!row) return;
    if (!row.header_ts) {
      await provisioner.ensure(sessionId);
      return;
    }
    try {
      const state = buildSessionCard(sessionId, status, poem);
      const card = renderSessionCard(state);
      await web.chat.update({
        channel: row.channel_id,
        ts: row.header_ts,
        text: card.text,
        blocks: card.blocks as never,
      });
      await provisioner.refreshMetadata(sessionId, buildSlackSessionTopic(state));
    } catch (e) {
      log.warn(`session header update failed session=${sessionId}: ${(e as Error).message}`);
    }
  }

  // session.ended: report の独白ポエムを抜いて header を「✅ Done + ポエム」に差し替える。
  async function renderEndedCard(sessionId: string): Promise<void> {
    const poem = deps.readModel.getEndedSessionPoem(sessionId);
    await renderHeaderCard(sessionId, "ended", poem);
  }

  // session channel のトップレベルに1件投稿し、posted ts を返す（messageMap 登録用）。
  async function postToSessionChannel(sessionId: string, text: string, author: string): Promise<string | null> {
    const surface = await provisioner.ensure(sessionId);
    try {
      const sanitized = sanitizeSlackMentions(truncateForSlack(wrapTablesInCode(text), 12000));
      const r = await web.chat.postMessage({
        channel: surface.channel_id,
        username: author,
        text: sanitized,
      });
      const ts = (r.ts as string) ?? null;
      log.info(`[verbose-slack-egress] channel relay ok session=${sessionId} channel=${surface.channel_id} ts=${ts ?? "?"} len=${text.length}`);
      return ts;
    } catch (e) {
      log.warn(`postMessage(session channel) failed session=${sessionId}: ${(e as Error).message}`);
      return null;
    }
  }

  // 最初のスレッド投稿で /rename 相当を発火し、 親カード（📌）を投稿本文から更新する。
  // current_task が空（= カードがセッション id 先頭8桁にフォールバックしている）ときだけ
  // 発火し、 prompt 由来の実 current_task は上書きしない。 1 セッション 1 回（in-memory）。
  const autoTitledSessions = new Set<string>();
  async function maybeAutoTitleFromFirstPost(sessionId: string, text: string): Promise<void> {
    if (autoTitledSessions.has(sessionId)) return;
    const session = deps.readModel.getSessionRelayState(sessionId);
    if (!session) return;
    if ((session.currentTask ?? "").trim()) { autoTitledSessions.add(sessionId); return; } // 既に題あり
    const title = deriveTitleFromPost(text);
    if (!title) return;
    autoTitledSessions.add(sessionId); // 二重発火防止（POST 前にマーク）
    try {
      const res = await fetch(`${deps.concordiaUrl}/v1/sessions/${encodeURIComponent(sessionId)}/title`, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ text: title }),
      });
      if (!res.ok) {
        log.warn(`[verbose-slack-egress] auto-title POST /title failed status=${res.status} session=${sessionId}`);
        autoTitledSessions.delete(sessionId); // 失敗時は再挑戦を許す
        return;
      }
      log.info(`[verbose-slack-egress] auto-title set session=${sessionId} title="${title}"`);
    } catch (e) {
      log.warn(`[verbose-slack-egress] auto-title network error session=${sessionId}: ${(e as Error).message}`);
      autoTitledSessions.delete(sessionId);
    }
  }

  async function handleChatPosted(ev: Extract<ConcordiaEvent, { type: "chat.posted" }>): Promise<void> {
    const row = deps.readModel.getChatMessage(ev.message_id);
    if (!row) return;
    // Slack ingress 由来の chat は既に Slack 上に表示済 → 自己ループ防止。
    if (row.metadata.source === "slack") {
      log.info(`chat.posted skipped — source=slack (self-loop) message_id=${row.id}`);
      return;
    }
    // 巡回チャットの個別チャンネル (子会社 guild 等) で受けた返信は本社の Slack へ転記しない。
    if (row.metadata.patrol_discord_channel_id) {
      log.info(`chat.posted skipped — patrol individual channel message_id=${row.id}`);
      return;
    }
    const author = row.authorLabel?.trim() || "Concordia";
    if (row.sessionId) {
      // 部署の出力方針で途中の発言を止めたセッションは、 本人宛ての添付つき成果物だけを流す (Discord と同じ)。
      const policy = deps.relayOutputPolicy?.(row.sessionId);
      if (policy && !shouldRelaySlackSessionChat(policy, { channel: row.channel, attachmentCount: row.metadata.attachment_paths?.length ?? 0 })) {
        log.info(`chat.posted skipped — intermediate output off session=${row.sessionId} message_id=${row.id}`);
        return;
      }
      log.info(`[verbose-slack-egress] chat.posted → channel session=${row.sessionId} message_id=${row.id} channel=${row.channel}`);
      const ts = await postToSessionChannel(row.sessionId, row.text, author);
      // リアクション逆引き用に ts → chat_messages.id を登録（👍 ワークフローの入口）。
      const surface = channels.findBySessionId(row.sessionId);
      if (ts && surface) messageMap.put(surface.channel_id, ts, row.id);
      // 添付 (attachment_paths) は本文の直後に同じ session channel へ上げる。
      if (surface) await relayAttachments(surface.channel_id, row);
      // 最初の投稿なら投稿本文からカードのやる事(📌)を起こす（/rename 相当）。
      void maybeAutoTitleFromFirstPost(row.sessionId, row.text).catch((e) =>
        log.warn(`auto-title (chat.posted): ${(e as Error).message}`),
      );
      return;
    }
    // セッション非紐付け（chitchat / consultation / 報告 等）はチャンネル直下へ。
    try {
      const mentionUserIds = [...new Set(
        (ev.mention_user_ids?.slack ?? []).filter((id) => /^[UW][A-Z0-9]{8,}$/.test(id)),
      )];
      const mentionPrefix = mentionUserIds.map((id) => `<@${id}>`).join(" ");
      const body = sanitizeSlackMentions(truncateForSlack(row.text, 12000));
      const text = mentionPrefix ? `${mentionPrefix} ${body}` : body;
      const r = await web.chat.postMessage({ channel: channelId, text: `*${author}* [${row.channel}]\n${text}` });
      if (typeof r.ts === "string") messageMap.put(channelId, r.ts, row.id);
    } catch (e) {
      log.warn(`postMessage(meta) failed message_id=${row.id}: ${(e as Error).message}`);
    }
    await relayAttachments(channelId, row);
  }

  // chat の添付をファイルとして上げる (無ければ何もしない)。 失敗は warn のみで投稿は落とさない。
  async function relayAttachments(targetChannelId: string, row: { id: number; metadata: { attachment_paths?: string[] } }): Promise<void> {
    if (!row.metadata.attachment_paths?.length) return;
    await uploadSlackAttachments(web, {
      channelId: targetChannelId,
      paths: row.metadata.attachment_paths,
      label: `message_id=${row.id}`,
      workspaceRoots: resolveWorkspaceRoots(),
    }, log);
  }

  // canonical session message (Discord egress と同じ出し分け、 session-message-egress.ts)。
  const sessionMessageDeps: SlackSessionMessageDeps = {
    client: web as unknown as SlackSessionMessageClient,
    deliveries: makeSessionMessageDeliveryRepo(deps.db),
    isSessionActive: (sessionId) => deps.readModel.isSessionActive(sessionId),
    ensureChannel: async (sessionId) => (await provisioner.ensure(sessionId)).channel_id,
    // AI の発言であることを表示名の先頭で示す (設計 第 4.4 章)。 人間の発言の転記には付けない。
    authorName: (sessionId, message) => {
      const name = message.author_type === "summary"
        ? "Conversation summary"
        : formatAuthorName(null, deps.readModel.getSessionRelayState(sessionId)?.roleLabel ?? null);
      return message.author_type === "user" ? name : withAiDisplayTag(name);
    },
    relayOutputPolicy: deps.relayOutputPolicy,
    log,
  };

  // 題が変わったら session channel を `cc-<題>` に改名する。 Discord と同じく、 AI の自動提案
  // (title-suggestion) の題では変えず、 手動 / リアクションの rename だけを反映する。
  async function renameSessionChannel(sessionId: string): Promise<void> {
    const titleEvent = deps.readModel.getSessionTitleEvent(sessionId);
    if (!titleEvent || titleEvent.source === "title-suggestion") return;
    await provisioner.rename(sessionId, titleEvent.title).catch((e) =>
      log.warn(`session channel rename session=${sessionId}: ${(e as Error).message}`));
  }

  async function handleSessionMessage(ev: Extract<ConcordiaEvent, { type: "session.message" }>): Promise<void> {
    const result = await relaySessionMessageToSlack(sessionMessageDeps, ev);
    if (!result.posted) return;
    // assistant 本文の最初の1件で /rename 相当（summary は題材にしない）。
    if (result.message.author_type === "assistant") {
      void maybeAutoTitleFromFirstPost(ev.target_session_id, result.message.content).catch((e) =>
        log.warn(`auto-title (session.message): ${(e as Error).message}`),
      );
    }
  }

  // question_id → 投稿した質問メッセージの channel/ts。回答時に質問自身を更新する。
  // 再起動で消えるが、その場合でも Concordia 側 markAnswered で再クリックは弾かれる。
  const questionMessages = new Map<number, { channelId: string; ts: string }>();

  async function handleQuestionPosted(ev: Extract<ConcordiaEvent, { type: "question.posted" }>): Promise<void> {
    const surface = await provisioner.ensure(ev.target_session_id);
    const { text, blocks } = buildQuestionBlocks(ev.question_id, ev.question, ev.options);
    try {
      const r = await web.chat.postMessage({ channel: surface.channel_id, text, blocks: blocks as never });
      if (typeof r.ts === "string") questionMessages.set(ev.question_id, { channelId: surface.channel_id, ts: r.ts });
    } catch (e) {
      log.warn(`question post failed session=${ev.target_session_id} qid=${ev.question_id}: ${(e as Error).message}`);
    }
  }

  async function handleOperationalClaim(
    ev: Extract<ConcordiaEvent, { type: "operational.claim.opened" | "operational.claim.released" }>,
  ): Promise<void> {
    if (ev.type === "operational.claim.opened" && !deps.readModel.isSessionActive(ev.target_session_id)) return;
    const surface = channels.findBySessionId(ev.target_session_id);
    if (!surface) return;
    await web.chat.postMessage({
      channel: surface.channel_id,
      text: sanitizeSlackMentions(renderOperationalClaimMessage(ev)),
      username: "Cc claims",
    });
  }

  // 回答済み / ローカル解決時に質問メッセージのボタンを外す（再クリック防止）。
  async function clearQuestionButtons(questionId: number, label: string): Promise<void> {
    const message = questionMessages.get(questionId);
    if (!message) return;
    questionMessages.delete(questionId);
    try {
      await web.chat.update({
        channel: message.channelId,
        ts: message.ts,
        text: label,
        blocks: [{ type: "section", text: { type: "mrkdwn", text: label } }] as never,
      });
    } catch (e) {
      log.warn(`clearQuestionButtons failed qid=${questionId}: ${(e as Error).message}`);
    }
  }

  function buildQuestionOtherModal(sessionId: string, questionId: number): Record<string, unknown> {
    return {
      type: "modal",
      callback_id: QUESTION_OTHER_MODAL_CALLBACK_ID,
      private_metadata: JSON.stringify({ session_id: sessionId, question_id: questionId }),
      title: { type: "plain_text", text: "自由入力" },
      submit: { type: "plain_text", text: "送信" },
      close: { type: "plain_text", text: "キャンセル" },
      blocks: [{
        type: "input",
        block_id: QUESTION_OTHER_BLOCK,
        label: { type: "plain_text", text: "回答" },
        element: {
          type: "plain_text_input",
          action_id: QUESTION_OTHER_ACTION,
          multiline: true,
          max_length: 2000,
        },
      }],
    };
  }

  // 「作業中」インジケータ: session channel のトップレベルに「🔄 作業中…」を出し、進捗で
  // 消して落ち着いたら出し直す。Discord と同じ platform 非依存コントローラを流用し、
  // post/remove だけ Slack channel 用に差す。spec/feature/working-indicator.md
  // 指示 (Slack inject) の受領 ✅。 セッションが動いた最初のタイミングで付ける (Discord と同じ契約)。
  const injectAck = createSlackInjectAck({ web, log });

  const idleSec = Math.max(15, Number(process.env.CONCORDIA_SLACK_WORKING_IDLE_SEC ?? "60") || 60);
  const working = new WorkingIndicator({
    idleMs: idleSec * 1000,
    log: (m) => log.info(`working-indicator: ${m}`),
    post: async (sessionId) => {
      const surface = await provisioner.ensure(sessionId);
      try {
        const r = await web.chat.postMessage({ channel: surface.channel_id, text: "🔄 *作業中…*" });
        return (r.ts as string) ?? null;
      } catch (e) {
        log.warn(`working post failed session=${sessionId}: ${(e as Error).message}`);
        return null;
      }
    },
    remove: async (sessionId, ts) => {
      const surface = channels.findBySessionId(sessionId);
      if (!surface) return;
      try { await web.chat.delete({ channel: surface.channel_id, ts }); } catch { /* best-effort: indicator may already be gone */ }
    },
  });

  // Slack user id → 表示名 のキャッシュ (users.info の呼び出し回数を抑える)。
  const slackNameCache = new Map<string, string>();
  async function resolveSlackName(userId: string): Promise<string> {
    if (!userId) return "Slack user";
    const cached = slackNameCache.get(userId);
    if (cached) return cached;
    try {
      const r = await web.users.info({ user: userId });
      const p = (r.user as { profile?: { display_name?: string; real_name?: string }; name?: string } | undefined);
      const name = p?.profile?.display_name?.trim() || p?.profile?.real_name?.trim() || p?.name || userId;
      slackNameCache.set(userId, name);
      return name;
    } catch {
      return userId;
    }
  }

  // 相手PF(Discord)由来の inject を Slack の該当 session channel に発言者付きで転記。
  // Slack 由来は元発言が channel に既出のため転記しない。制御 inject は ^discord: に
  // 一致せず除外。
  const sessionsCanvas = new SessionsCanvasController({
    client: web as unknown as SessionsCanvasClient,
    hubChannelId: channelId,
    getSessions: () => deps.readModel.listSlackSessionIndex?.() ?? [],
    channelForSession: (sessionId) => channels.findBySessionId(sessionId)?.channel_id ?? null,
    configGet: (key) => deps.slackConfigRepo.get(key),
    configSet: (key, value) => deps.slackConfigRepo.set(key, value),
    configDelete: (key) => deps.slackConfigRepo.delete(key),
    log: { info: (message) => log.info(`sessions-canvas: ${message}`), warn: (message) => log.warn(`sessions-canvas: ${message}`) },
  });

  const archiveLifecycle = new SlackSessionArchiveLifecycle({
    repo: channels,
    client: web as unknown as SlackArchiveClient,
    delaySeconds: env.archiveDelayMin * 60,
    onArchived: () => sessionsCanvas.schedule(),
    log: { info: (message) => log.info(message), warn: (message) => log.warn(message) },
  });

  async function handleSessionStarted(sessionId: string): Promise<void> {
    // 同じ session_id の再開 (再接続/resume) であれば、 session.ended で立った
    // archive 予約をここで取り消す。 取り消さないと、 再開後もアクティブな
    // チャンネルが次の sweep で誤って archive されてしまう (継続レビュー指摘)。
    archiveLifecycle.cancel(sessionId);
    const destination = !channels.findBySessionId(sessionId) && deps.readModel.getConfluxSlackChannel?.(sessionId);
    const sessionChannel = await provisioner.ensure(sessionId);
    if (destination && destination !== sessionChannel.channel_id) {
      try {
        await web.chat.postMessage({ channel: destination, text: `Conflux の作業を開始しました。 <#${sessionChannel.channel_id}>` });
      } catch {
        log.warn("Conflux Slack destination notice failed");
      }
    }
    await inviteSessionStarter(sessionId);
    sessionsCanvas.schedule();
  }

  async function handleSessionEnded(sessionId: string): Promise<void> {
    working.clear(sessionId);
    starterInviter.forget(sessionId);
    alwaysInviter.forget(sessionId);
    await provisioner.ensure(sessionId);
    await renderEndedCard(sessionId);
    await archiveLifecycle.schedule(sessionId);
    sessionsCanvas.schedule();
  }

  const unsubscribe = eventBus.subscribe((ev) => {
    if (ev.type === "session.started") {
      void handleSessionStarted(ev.session_id).catch((e) =>
        log.warn(`session.started channel provisioning: ${(e as Error).message}`));
    } else if (ev.type === "chat.posted") {
      void handleChatPosted(ev).catch((e) => log.warn(`chat.posted dispatch: ${(e as Error).message}`));
      if (ev.session_id) working.noteProgress(ev.session_id);
    } else if (ev.type === "session.message") {
      void handleSessionMessage(ev).catch((e) => log.warn(`session.message dispatch: ${(e as Error).message}`));
      working.noteProgress(ev.target_session_id);
      void injectAck.onSessionProgress(ev.target_session_id);
    } else if (ev.type === "question.posted") {
      void handleQuestionPosted(ev).catch((e) => log.warn(`question.posted dispatch: ${(e as Error).message}`));
      sessionsCanvas.schedule();
    } else if (ev.type === "question.answered") {
      // 回答者 (Genius の自動回答など) と回答内容を残す。自由文の回答 (index -1) も正しく出す。
      void clearQuestionButtons(ev.question_id, slackAnsweredLabel(ev));
      sessionsCanvas.schedule();
    } else if (ev.type === "question.resolved") {
      void clearQuestionButtons(ev.question_id, "✅ *回答済み（ローカル）*");
      sessionsCanvas.schedule();
    } else if (ev.type === "operational.claim.opened" || ev.type === "operational.claim.released") {
      void handleOperationalClaim(ev).catch((e) =>
        log.warn(`claim lifecycle post failed session=${ev.target_session_id}: ${(e as Error).message}`));
    } else if (ev.type === "session.inject") {
      // Discord 由来の指示は Slack に転記しない (Discord の動きに揃える、 2026-10-22 ユーザ指示)。
      // 最初の人間 inject で起動者が確定する。 既に招待済みなら invite 側で何もしない。
      const requester = parseRequesterSource(ev.source);
      if (requester) void inviteSessionStarter(ev.target_session_id, requester);
    } else if (ev.type === "session.event" && ev.kind === "prompt") {
      working.noteProgress(ev.session_id);
      // codex 等で session.message より先に prompt が来る経路。 Slack 由来の prompt だけで ✅ を付ける。
      const source = deps.readModel.getSessionPromptEvent(ev.session_id)?.source;
      if (parseInjectSource(source).platform === "slack" || source === "slack-enter-fallback") {
        void injectAck.onSessionProgress(ev.session_id);
      }
    } else if (ev.type === "session.event" && (ev.kind === "title_renamed" || ev.kind === "task_update")) {
      void renderHeaderCard(ev.session_id).catch((e) => log.warn(`session header reflect: ${(e as Error).message}`));
      if (ev.kind === "title_renamed") void renameSessionChannel(ev.session_id);
      sessionsCanvas.schedule();
    } else if (ev.type === "report.generated") {
      void renderEndedCard(ev.session_id).catch((e) => log.warn(`ended header report: ${(e as Error).message}`));
      sessionsCanvas.schedule();
    } else if (ev.type === "session.ended") {
      void handleSessionEnded(ev.session_id).catch((e) => log.warn(`session.ended lifecycle: ${(e as Error).message}`));
    } else if (ev.type === "session.lost") {
      working.clear(ev.session_id);
      sessionsCanvas.schedule();
    }
  });

  // ─── ingress: Slack message → Concordia inject / chat ──────────────────────
  // 持ち主でない人の発言の保留と、 持ち主のスレッド返信による採用・破棄 (conversation-hold.md)。
  const heldInputs = createHeldInputStore({ ttlMs: deps.heldInputTtlMs });
  const heldInputSweep = setInterval(() => heldInputs.sweep(), HELD_INPUT_SWEEP_INTERVAL_MS);
  heldInputSweep.unref?.();
  const conversationHold = createSlackConversationHold({
    store: heldInputs,
    inputAuthority: deps.inputAuthority,
    sessionAccount: deps.sessionAccount,
    isSessionActive: (sessionId) => deps.readModel.isSessionActive(sessionId),
    resolveName: resolveSlackName,
    postThreadReply: async (channel, threadTs, text) => {
      await web.chat.postMessage({ channel, thread_ts: threadTs, text });
    },
    inject: (input) => injectToSession(deps, input.sessionId, input.text, input.source, input.authorLabel),
    onInjected: (sessionId, channel, ts) => injectAck.record(sessionId, channel, ts),
    log,
  });
  const articleScopes = (process.env.CC_KNOWLEDGE_SLACK_SCOPES ?? "").split(",").map(scope => scope.trim()).filter(Boolean);
  const watches = watchedChannels(deps.db);
  const watchesSlack = (team: string, channel: string) => watches.has("slack",team,channel);
  // 監視チャンネルの投稿の自動受付は設定がオンのときだけ (KF-10)。 振り分け (KF-6) は設定に依らない。
  const saveArticleReceipt = createAutoArticleInbox(deps.db, articleScopes, watchesSlack, () => watches.autoReceive());
  const saveRequestedArticle = createRequestedArticleInbox(deps.db);
  const ownsArticleChannel = articleChannelOwner(articleScopes, watchesSlack);
  initializeLedger(deps.db);
  socket.on("message", async ({ event, body, ack }: { event: SlackMessageEvent; body?: {team_id?: string; event_id?: string}; ack: () => Promise<void> }) => {
    try {
      if (event) saveArticleReceipt(body?.team_id, body?.event_id, event, botUserId);
    } catch (error) {
      log.warn(`Knowledge flow receipt failed: ${(error as Error).message}`);
      return;
    }
    try { await ack(); } catch {}
    try {
      if (!event) return;
      if (knowledgeSearchIngress?.onMessage(body?.team_id, event)) return;
      // ナレッジフローの監視チャンネルの投稿はナレッジフローが受け持つ。 Cc の通常の受付 (セッション振り分け・チャット) へは回さない (KF-6)。
      if (ownsArticleChannel(body?.team_id, event.channel)) return;
      // 保留した発言のスレッドへの持ち主の「採用」「破棄」。 スレッド返信は通常の振り分けでは捨てるので先に見る。
      if (await conversationHold.handleThreadCommand(event)) return;
      const route = routeSlackChannelMessage({
        event,
        hubChannelId: channelId,
        botUserId,
        sessionForChannel: (candidate) => channels.findByChannelId(candidate)?.session_id ?? null,
        // 終了済み session のチャンネル (archive 待ちで残っている間) への投稿を
        // inject 扱いにしない (継続レビュー指摘: session-channel-routing.ts:28)。
        isSessionActive: (sessionId) => deps.readModel.isSessionActive(sessionId),
      });
      if (route.kind === "ignore") {
        if (route.reason === "thread_reply") {
          log.info(`Slack thread reply ignored; session routing requires a top-level channel message channel=${event.channel ?? "?"}`);
        } else if (route.reason === "session_inactive") {
          log.info(`Slack message ignored; mapped session is no longer active channel=${event.channel ?? "?"}`);
        }
        return;
      }
      const text = (event.text ?? "").trim();
      if (!text || text.startsWith("//")) return;

      // ここから先は LLM に届く経路。 発言者を社員名簿へ記録する (Discord ingress と同じ)。
      // Slack は guild nickname に相当する値がイベントに無いので user ID のみ記録し、
      // 表示名は WebUI で補える扱いにする。
      if (event.user) deps.recordStaffAccess?.({ userId: event.user });

      if (route.kind === "session") {
        // 単発絵文字は専用 session channel 内だけで RWF に流す。直近 chat 行が無くても
        // session 文脈で起動し、本文だけを空として扱う (Discord ingress と同じ契約)。
        const reactionRoute = classifyReactionIngress({
          text,
          normalize: slackEmojiTextToUnicode,
          classify: (emoji) => getRwf().classifyReactionWorkflow(emoji, deps.resolveReactionMappings?.()),
          isStandaloneEmoji: getRwf().isStandaloneEmoji,
          isNamedEmoji: (value) => /^:[a-z0-9_+'-]+:$/i.test(value),
        });
        if (
          reactionRoute.kind !== "prompt" &&
          (!event.user || !deps.isReactionWorkflowUserAllowed?.(event.user))
        ) {
          log.info(`emoji workflow ignored unauthorized user=${event.user ?? "-"}`);
          return;
        }
        if (reactionRoute.kind === "workflow") {
          const target: WorkflowTargetSnapshot | null = deps.readModel.getLatestWorkflowTargetForSession(route.sessionId);
          const sessionState = deps.readModel.getSessionRelayState(route.sessionId);
          void reactionWorkflow
            .handle(
              {
                dedupeKey: target ? `chat:${target.id}` : `slack:${event.ts}`,
                platform: "slack",
                sourceMessageId: `${event.channel}:${event.ts}`,
                emoji: reactionRoute.emoji,
                userId: event.user ?? "slack",
                messageText: target?.text ?? "",
                authorLabel: target?.authorLabel ?? "unknown",
                repoPath: target?.repoPath ?? sessionState?.repoPath ?? null,
                sessionActive: target?.sessionActive ?? sessionState?.status === "active",
                sessionId: route.sessionId,
              },
              (action) => {
                void web.chat
                  .postMessage({ channel: route.channelId, text: getRwf().reactionAckText(action, reactionRoute.emoji) })
                  .catch((e) => log.warn(`emoji workflow ack: ${(e as Error).message}`));
              },
              (action, result) => {
                const prefix = result.ok ? "✅" : "⚠️";
                void web.chat
                  .postMessage({
                    channel: route.channelId,
                    text: `${prefix} ${getRwf().WORKFLOW_ACTION_HELP[action].label}\n\n${result.text}`,
                  })
                  .catch((e) => log.warn(`emoji workflow result: ${(e as Error).message}`));
              },
            )
            .catch((e) => log.warn(`emoji workflow: ${(e as Error).message}`));
          return;
        }
        if (reactionRoute.kind === "unsupported-emoji") {
          log.info(`reaction-workflow: standalone emoji "${text}" has no workflow action → reject (prompt not forwarded)`);
          return;
        }
      }

      if (route.kind === "session") {
        // 持ち主は渡す・許可した相手は別アカウントのセッションだけ・他は AI に渡さず保留する。
        if (await conversationHold.gateSessionMessage(event, route.sessionId, text) === "held") return;
        const authorName = await resolveSlackName(event.user ?? "");
        const injected = await injectToSession(deps, route.sessionId, text, `slack:${event.user}:${event.ts}`, authorName);
        if (injected && event.channel && event.ts) injectAck.record(route.sessionId, event.channel, event.ts);
        return;
      }
      // Hub のトップレベル発言 = 既存 consultation メタチャットへ。
      const relaySessionId = deps.readModel.getLatestWorkflowTargetForChannel("consultation")?.sessionId ?? null;
      await postChat(deps, text, event.user ?? "slack-user", relaySessionId);
    } catch (e) {
      log.warn(`ingress message handler: ${(e as Error).message}`);
    }
  });

  // ─── interaction: spawn モーダル送信 / 質問ボタン → answer-question ─────────
  socket.on("interactive", async ({ body, ack }: { body: SlackInteractionBody; ack: (res?: unknown) => Promise<void> }) => {
    // `/co-spawn` モーダル: テンプレ選択 (block_actions) → その input_schema を入力欄に
    // 展開するため views.update で②に差し替える。
    if (body?.type === "block_actions") {
      const selectedCall = parseDelegationSelectAction(body);
      if (selectedCall && body.view?.id) {
        try { await ack(); } catch {}
        try {
          const templates = await listDelegationTemplates({ concordiaUrl: deps.concordiaUrl });
          const selected = templates.find((t) => t.call_name === selectedCall) ?? null;
          const workdirs = listWorkdirOptions(resolveWorkspaceRoots());
          await web.views.update({ view_id: body.view.id, view: buildDelegationModalView(templates, workdirs, selected) as never });
        } catch (e) {
          log.warn(`delegation modal update: ${(e as Error).message}`);
        }
        return;
      }
    }
    // `/co-spawn` モーダル送信 → 選んだテンプレを /v1/delegation/invoke {spawn:true} で起動。
    // ack() でモーダルを閉じ、 結果はチャンネルに通知 (view_submission は response_url を持たない)。
    if (body?.type === "view_submission" && body.view?.callback_id === DELEGATION_MODAL_CALLBACK_ID) {
      const parsed = parseDelegationModalSubmit(body.view);
      if (!parsed) { try { await ack(); } catch {} log.warn("delegation modal submit: missing call_name"); return; }
      // テンプレ select の再描画 (views.update) が競合/失敗すると引数入力欄が未描画のまま
      // submit でき、 private_metadata 由来の args が欠落する。権威 schema を再取得して
      // 突き合わせ、 未入力の必須 string arg (典型は task) は「初回指示」で補い、
      // それでも欠ける場合はモーダルを閉じずインラインエラーで知らせる。
      let schema: { name: string; type: "string" | "number" | "boolean"; required: boolean }[] = [];
      // task 未入力時のフォールバック: テンプレの description → title（spawn 時はテンプレから取れる）。
      let fallbackTask = "";
      try {
        const tpls = await listDelegationTemplates({ concordiaUrl: deps.concordiaUrl });
        const tpl = tpls.find((t) => t.call_name === parsed.call_name);
        schema = (tpl?.input_schema ?? []).map((s) => ({ name: s.name, type: s.type, required: s.required }));
        fallbackTask = (tpl?.description ?? "").trim() || (tpl?.title ?? "").trim();
      } catch (e) {
        log.warn(`delegation modal submit: schema fetch failed: ${(e as Error).message}`);
      }
      const { args, extra_prompt, missingRequired } = reconcileDelegationArgs(parsed, schema, fallbackTask);
      if (missingRequired.length) {
        try {
          await ack({ response_action: "errors", errors: { [PROMPT_BLOCK]: `必須項目「${missingRequired.join("・")}」が未入力です。タスク内容を入力してください。` } });
        } catch (e) { log.warn(`delegation modal submit: ack(errors) failed: ${(e as Error).message}`); }
        return;
      }
      try { await ack(); } catch {}
      try {
        const resultText = await invokeDelegation(
          slashDepsFor(body.user?.id),
          { call_name: parsed.call_name, args, cwd: parsed.cwd, extra_prompt, triggered_by: `slack:${body.user?.id ?? ""}` },
        );
        // 起動完了メッセージは発火者のみ見える ephemeral にする（チャンネルに残さない）。
        const spawnUserId = body.user?.id ?? "";
        if (spawnUserId) {
          await web.chat.postEphemeral({ channel: channelId, user: spawnUserId, text: resultText });
        } else {
          await web.chat.postMessage({ channel: channelId, text: resultText });
        }
      } catch (e) {
        log.warn(`delegation modal submit: ${(e as Error).message}`);
      }
      return;
    }
    if (body?.type === "view_submission" && body.view?.callback_id === QUESTION_OTHER_MODAL_CALLBACK_ID) {
      if (!isOwnerUser(body.user?.id)) {
        try { await ack({ response_action: "errors", errors: { [QUESTION_OTHER_BLOCK]: QUESTION_OWNER_ONLY } }); } catch {}
        return;
      }
      let meta: { session_id?: string; question_id?: number } = {};
      try { meta = JSON.parse(body.view.private_metadata ?? "{}"); } catch {}
      const text = readSlackInputValue(body.view.state?.values, QUESTION_OTHER_BLOCK, QUESTION_OTHER_ACTION);
      const questionId = Number(meta.question_id);
      if (!meta.session_id || !Number.isInteger(questionId)) {
        try { await ack({ response_action: "errors", errors: { [QUESTION_OTHER_BLOCK]: "質問情報が見つかりません。" } }); } catch {}
        return;
      }
      if (!text) {
        try { await ack({ response_action: "errors", errors: { [QUESTION_OTHER_BLOCK]: "回答を入力してください。" } }); } catch {}
        return;
      }
      try { await ack(); } catch {}
      try {
        const res = await fetch(
          `${deps.concordiaUrl}/v1/sessions/${encodeURIComponent(meta.session_id)}/answer-question`,
          {
            method: "POST",
            headers: { "content-type": "application/json" },
            body: JSON.stringify({ question_id: questionId, other_text: text }),
          },
        );
        if (!res.ok) {
          log.warn(`answer-question(other) failed status=${res.status} qid=${questionId}`);
          return;
        }
        await clearQuestionButtons(questionId, "自由入力");
      } catch (e) {
        log.warn(`question other submit: ${(e as Error).message}`);
      }
      return;
    }
    try { await ack(); } catch {}
    try {
      const action = body?.actions?.[0];
      if (!action?.action_id) return;
      if (knowledgeSearchIngress && await knowledgeSearchIngress.onTrialAction({
        actionId: action.action_id, value: action.value, userId: body.user?.id, channelId: body.channel?.id,
        threadTs: body.message?.thread_ts ?? body.message?.ts,
      })) return;
      const other = parseOtherAnswerActionId(action.action_id);
      const answer = other ? null : parseAnswerActionId(action.action_id);
      if ((other || answer) && !isOwnerUser(body.user?.id)) {
        await postQuestionOwnerOnly(body);
        return;
      }
      if (other) {
        const sessionRow = body.channel?.id ? channels.findByChannelId(body.channel.id) : null;
        if (!sessionRow?.session_id || !body.trigger_id) return;
        await web.views.open({
          trigger_id: body.trigger_id,
          view: buildQuestionOtherModal(sessionRow.session_id, other.questionId) as never,
        });
        return;
      }
      const parsed = answer;
      if (!parsed) return;
      const sessionRow = body.channel?.id ? channels.findByChannelId(body.channel.id) : null;
      if (!sessionRow) return;
      const res = await fetch(
        `${deps.concordiaUrl}/v1/sessions/${encodeURIComponent(sessionRow.session_id)}/answer-question`,
        {
          method: "POST",
          headers: { "content-type": "application/json" },
          body: JSON.stringify({ question_id: parsed.questionId, answer_index: parsed.answerIndex }),
        },
      );
      if (!res.ok) {
        log.warn(`answer-question failed status=${res.status} qid=${parsed.questionId}`);
        return;
      }
      // 回答済みを反映してボタンを除去（古いボタンの再クリックを防ぐ）。
      if (body.channel?.id && body.message?.ts) {
        try {
          await web.chat.update({
            channel: body.channel.id,
            ts: body.message.ts,
            text: `✅ 回答済み (選択肢 ${parsed.answerIndex + 1})`,
            blocks: [{ type: "section", text: { type: "mrkdwn", text: `✅ *回答済み* — 選択肢 ${parsed.answerIndex + 1}` } }] as never,
          });
        } catch (e) {
          log.warn(`chat.update after answer failed: ${(e as Error).message}`);
        }
      }
    } catch (e) {
      log.warn(`interaction handler: ${(e as Error).message}`);
    }
  });

  // ─── slash commands: /concordia <sub> （読み取り系 stat/prs/help、v0.2）──────
  // Slack app の Slash Commands に `/concordia` を 1 個登録しておく（Socket Mode
  // 経由なので request URL は不要）。spec/feature/slack-platform.md 参照。
  socket.on(
    "slash_commands",
    async ({ body, ack }: { body: { command?: string; text?: string; trigger_id?: string; user_id?: string }; ack: (res?: unknown) => Promise<void> }) => {
      try {
        // `/co-spawn`: 引数なし → delegation テンプレ選択モーダル、 引数あり → 即 raw spawn。
        if ((body?.command ?? "").trim() === "/co-spawn") {
          const slashDeps = slashDepsFor(body.user_id);
          if (!isSlackLaunchAuthorized(slashDeps)) {
            await ack({
              response_type: "ephemeral",
              text: await forwardSlackLaunchRequest(slashDeps, "/co-spawn による起動", (body?.text ?? "").trim() || null),
            });
            return;
          }
          const args = (body?.text ?? "").trim();
          if (!args && body.trigger_id) {
            await ack();
            try {
              const templates = await listDelegationTemplates({ concordiaUrl: deps.concordiaUrl });
              if (templates.length === 0) {
                await web.chat.postEphemeral({
                  channel: channelId,
                  user: body.user_id ?? "",
                  text: "アクティブな委託テンプレートがありません。`/co-spawn claude` で素のセッションを起動できます。",
                });
                return;
              }
              const workdirs = listWorkdirOptions(resolveWorkspaceRoots());
              await web.views.open({ trigger_id: body.trigger_id, view: buildDelegationModalView(templates, workdirs) as never });
            } catch (e) {
              log.warn(`views.open(delegation) failed: ${(e as Error).message}`);
            }
            return;
          }
          const parts = args.split(/\s+/).filter(Boolean);
          const resultText = await spawnSession(slashDeps, parts[0], parts.slice(1).join(" "));
          await ack({ response_type: "ephemeral", text: resultText });
          return;
        }
        // `/co-<sub>`（spawn 以外）→ 対応サブコマンドへ dispatch。
        // 例: `/co-stat` → `stat`、 `/co-end ab12` → `end ab12`。
        const coSub = subFromCoCommand(body?.command);
        if (coSub) {
          const out = await runSlackSlash(slashDepsFor(body.user_id), `${coSub} ${body?.text ?? ""}`.trim());
          await ack({ response_type: "ephemeral", text: out });
          return;
        }
        const text = await runSlackSlash(slashDepsFor(body.user_id), body?.text ?? "");
        await ack({ response_type: "ephemeral", text });
      } catch (e) {
        try { await ack({ response_type: "ephemeral", text: `エラー: ${(e as Error).message}` }); } catch {}
      }
    },
  );

  // ─── custom function: spawn_session（Workflow Builder のカスタムステップ）──────
  // Slack App manifest に function `spawn_session`（inputs: provider, cwd）を定義し、
  // Workflow Builder からステップとして呼ぶ。実行時に function_executed が Socket Mode
  // で届くので、 slash と同じ spawnSession() に流して結果を completeSuccess で返す。
  // slash のように毎回 provider/cwd を打たず、 フォームのドロップダウンで起動できる。
  // 設定手順は spec/setup/slack.md「Slack カスタムワークフロー」節。
  socket.on(
    "function_executed",
    async ({ event, ack }: { event: SlackFunctionExecutedEvent; ack: () => Promise<void> }) => {
      try { await ack(); } catch {}
      const execId = event?.function_execution_id;
      if (!execId) return;
      try {
        if (event.function?.callback_id === KNOWLEDGE_SEARCH_FUNCTION_ID) {
          if (!knowledgeSearchIngress) throw new Error("ナレッジ検索は有効になっていません");
          const kin = event.inputs ?? {};
          const result = await knowledgeSearchIngress.onFunction({ executionId: execId, query: kin.query, channelId: kin.channel_id, userId: event.user_id ?? kin.user_id });
          await web.functions.completeSuccess({ function_execution_id: execId, outputs: { result } });
          return;
        }
        if (event.function?.callback_id !== "spawn_session") return; // 想定外の function は無視
        const inputs = event.inputs ?? {};
        const actorUserId = event.user_id ?? inputs.user_id;
        const result = await spawnSession(slashDepsFor(actorUserId), inputs.provider, inputs.cwd);
        await web.functions.completeSuccess({ function_execution_id: execId, outputs: { result } });
      } catch (e) {
        const msg = (e as Error).message;
        log.warn(`function_executed(${event.function?.callback_id ?? "?"}) handler: ${msg}`);
        try { await web.functions.completeError({ function_execution_id: execId, error: msg }); } catch {}
      }
    },
  );

  // ─── reaction_added: リアクションを「指示」として処理に流す（👍=実装着手 等）──
  // 2026-06-10 改訂: chat_messages / message-map には依存せず、 リアクション対象
  // メッセージ本文を Slack API (conversations.history) から直接取得して解釈する。
  // → 専用 session channel 内のメッセージだけで発火する。安全弁 OFF なら無処理。
  socket.on("reaction_added", async ({ event, body, ack }: { event: SlackReactionEvent; body?: {team_id?: string}; ack: () => Promise<void> }) => {
    // 📚 はナレッジフローの起動 (KF-9)。 受付を確定できたときだけ受領応答し、失敗は Slack の再送に任せる (KF-1)。
    if (event && isSlackKnowledgeReaction(event)) {
      try {
        await receiveSlackKnowledgeReaction({
          receive: saveRequestedArticle, botUserId,
          fetchMessages: async (channel, ts) => (await web.conversations.replies({ channel, ts, latest: ts, oldest: ts, inclusive: true, limit: 10 })).messages ?? [],
          isIntakeUserAllowed: deps.isKnowledgeIntakeUserAllowed,
          recordStaffAccess: deps.recordStaffAccess,
          log: (message) => log.info(message),
        }, body?.team_id, event);
      } catch (error) {
        log.warn(`Knowledge flow reaction failed: ${(error as Error).message}`);
        return;
      }
      try { await ack(); } catch {}
      return;
    }
    try { await ack(); } catch {}
    try {
      if (!reactionWorkflow) return;
      if (!event || event.item?.type !== "message") return;
      if (botUserId && event.user === botUserId) return; // bot 自身のリアクションは無視
      if (event.user) deps.recordStaffAccess?.({ userId: event.user });
      if (!event.user || !deps.isReactionWorkflowUserAllowed?.(event.user)) {
        log.info(`reaction_added ignored unauthorized user=${event.user ?? "-"}`);
        return;
      }
      const ch = event.item.channel;
      const ts = event.item.ts;
      if (!ch || !ts) return;
      const sessionSurface = channels.findByChannelId(ch);
      if (!sessionSurface) return;
      const emoji = slackReactionToUnicode(event.reaction ?? "");
      if (!emoji) return; // ワークフロー対象外の絵文字

      // メッセージ本文を Slack API から直接取得 (取れなくても残作業系は本文不要で続行)。
      let messageText = "";
      let authorLabel = event.user ?? "unknown";
      try {
        const hist = await web.conversations.history({ channel: ch, latest: ts, oldest: ts, inclusive: true, limit: 1 });
        const m = hist.messages?.[0] as { text?: string; user?: string } | undefined;
        if (m) {
          messageText = m.text ?? "";
          if (m.user) authorLabel = m.user;
        }
      } catch { /* 本文無しで続行 */ }

      const sessionState = deps.readModel.getSessionRelayState(sessionSurface.session_id);
      await reactionWorkflow.handle(
        {
          dedupeKey: `${ch}:${ts}`,
          platform: "slack",
          sourceMessageId: `${ch}:${ts}`,
          emoji,
          userId: event.user ?? "",
          messageText,
          authorLabel,
          repoPath: sessionState?.repoPath ?? null,
          sessionActive: sessionState?.status === "active",
          sessionId: sessionSurface.session_id,
        },
        (action) => {
          void web.chat
            .postMessage({ channel: ch, text: getRwf().reactionAckText(action, emoji) })
            .catch((e) => log.warn(`reaction ack: ${(e as Error).message}`));
        },
        (action, result) => {
          const prefix = result.ok ? "✅" : "⚠️";
          void web.chat
            .postMessage({
              channel: ch,
              text: `${prefix} ${getRwf().WORKFLOW_ACTION_HELP[action].label}\n\n${result.text}`,
            })
            .catch((e) => log.warn(`reaction result: ${(e as Error).message}`));
        },
      );
    } catch (e) {
      log.warn(`reaction_added handler: ${(e as Error).message}`);
    }
  });

  socket.on("error", (e: Error) => log.warn(`socket error: ${e?.message ?? String(e)}`));

  await socket.start();
  const stopArticleDelivery = startThreadDelivery(deps.db, async (channel, thread, text) => {
    await web.chat.postMessage({channel, thread_ts: thread, text: sanitizeSlackMentions(text),
      mrkdwn: false, unfurl_links: false, unfurl_media: false});
  }, message => log.warn(message));
  log.info(`Slack platform connected (channel=${channelId}, bot=${botUserId ?? "?"})`);

  await archiveLifecycle.start();
  const activeSessions = (deps.readModel.listSlackSessionIndex?.() ?? [])
    .filter((session) => session.status === "active");
  const reconciled = await Promise.allSettled(
    activeSessions.map(async (session) => {
      await provisioner.ensure(session.sessionId);
      await inviteSessionStarter(session.sessionId);
    }),
  );
  reconciled.forEach((result, index) => {
    if (result.status === "rejected") {
      log.warn(`Slack startup session provisioning failed session=${activeSessions[index].sessionId}: ${result.reason instanceof Error ? result.reason.message : String(result.reason)}`);
    }
  });
  await sessionsCanvas.refreshNow();

  // ─── cost Canvas: Discord の cost チャンネルと同じ集計を「コスト」Canvas に毎回反映 ──
  // canvas_id は slack_config に保存し (= 親 (= Canvas) の id を持っておく)、 以後は edit で
  // 同じ Canvas を上書きする。Discord の cost-channel と同じ refresh 間隔 (既定 10 分)。
  const costCanvasClient: CostCanvasClient = {
    canvases: { edit: (args) => web.canvases.edit(args as never) },
    conversations: { canvases: { create: (args) => web.conversations.canvases.create(args as never) } },
  };
  const refreshCostCanvas = () =>
    upsertCostCanvas({
      client: costCanvasClient,
      channelId,
      readModel: deps.readModel,
      configGet: (k) => deps.slackConfigRepo.get(k),
      configSet: (k, v) => deps.slackConfigRepo.set(k, v),
      configDelete: (k) => deps.slackConfigRepo.delete(k),
      log: { info: (m) => log.info(`cost-canvas: ${m}`), warn: (m) => log.warn(`cost-canvas: ${m}`) },
    }).catch((e) => log.warn(`cost canvas refresh failed: ${(e as Error).message}`));
  void refreshCostCanvas();
  const costMins = Math.max(10, Number(process.env.CONCORDIA_SLACK_COST_REFRESH_MIN ?? "10") || 10);
  const costCanvasTimer: ReturnType<typeof setInterval> = setInterval(() => { void refreshCostCanvas(); }, costMins * 60 * 1000);
  costCanvasTimer.unref?.();

  let stopped = false;
  return {
    name: "slack",
    async postToSession(input) {
      await postToSessionChannel(input.sessionId, input.text, input.authorLabel?.trim() || "Concordia");
    },
    async ensureSessionSurface(sessionId) {
      await provisioner.ensure(sessionId);
      await renderHeaderCard(sessionId);
      sessionsCanvas.schedule();
    },
    async postQuestion(input) {
      await handleQuestionPosted({
        type: "question.posted",
        target_session_id: input.target_session_id,
        question_id: input.question_id,
        question: input.question,
        options: input.options,
        ts: Math.floor(Date.now() / 1000),
      });
    },
    // 生の transcript frame は Slack へ直接流さない。 projector が作る session.message を
    // handleSessionMessage が Discord と同じ規則で出し分ける。
    async relayFrame() {},
    async stop() {
      if (stopped) return;
      stopped = true;
      await stopLifecycle([
        { name: "knowledge article delivery", stop: async () => { await stopArticleDelivery?.(); } },
        { name: "cost canvas timer", stop: () => clearInterval(costCanvasTimer) },
        { name: "held input sweep", stop: () => clearInterval(heldInputSweep) },
        { name: "event subscription", stop: () => unsubscribe() },
        { name: "working indicators", stop: () => {
          for (const session of deps.readModel.listSlackSessionIndex?.() ?? []) working.clear(session.sessionId);
        } },
        { name: "archive lifecycle", stop: () => archiveLifecycle.stop() },
        { name: "sessions canvas", stop: () => sessionsCanvas.stop() },
        { name: "socket", stop: () => socket.disconnect() },
      ], (message) => log.warn(message));
    },
  };
}

interface SlackMessageEvent {
  type?: string;
  subtype?: string;
  bot_id?: string;
  user?: string;
  text?: string;
  channel?: string;
  ts?: string;
  thread_ts?: string;
}
interface SlackInteractionBody {
  type?: string;
  actions?: Array<{ action_id?: string; value?: string; selected_option?: { value?: string } }>;
  channel?: { id?: string };
  message?: { ts?: string; thread_ts?: string };
  user?: { id?: string };
  trigger_id?: string;
  view?: { id?: string; callback_id?: string; private_metadata?: string; state?: { values?: Record<string, unknown> } };
}
interface SlackReactionEvent {
  type?: string;
  user?: string;
  reaction?: string;
  item?: { type?: string; channel?: string; ts?: string };
  item_user?: string;
}
interface SlackFunctionExecutedEvent {
  type?: string;
  function?: { callback_id?: string };
  /** Slack workflow actor. If the event omits it, a workflow input must carry user_id. */
  user_id?: string;
  inputs?: { provider?: string; cwd?: string; user_id?: string; query?: string; channel_id?: string };
  function_execution_id?: string;
}
