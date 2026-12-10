import { ChannelType, type Message, type MessageReplyOptions } from "discord.js";
import type { ChatChannel, ChatRepo } from "../db/chat-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DiscordConfigRepo, DiscordMessageMapRepo, DiscordSessionChannelsRepo } from "../db/discord-repo.js";
import { isControlTrigger, postControlPanel } from "./control.js";
import { metaKindToChatChannel, type MetaChannelKind } from "./types.js";
import { recordInjectAck } from "./inject-ack.js";
import { patrolChannelChatBody, patrolReplyChatBody, resolvePatrolChannelReply } from "./patrol-reply-ingress.js";
import { injectSession } from "../platform/session-inject.js";
import { injectHttpFailureReply } from "./inject-failure-reply.js";
import { detectsEndSessionRequest, markEndSessionRequested } from "../shared/end-session-request.js";
import { detectsConsultEndWord } from "../consultation/consult-end-word.js";
import { classifyReactionIngress } from "../platform/reaction-ingress.js";
import { type WorkflowAction, type ReactionWorkflowInput, type WorkflowResultRelay } from "../platform/reaction-workflow.js";
import { getRwf } from "../platform/reaction-workflow-loader.js";
import { eventBus } from "../events.js";
import {
  buildDiscordImageInjectText,
  publicDiscordImageError,
  storeDiscordImages,
} from "./image-inbox.js";
import {
  buildDiscordFileInjectText,
  publicDiscordFileError,
  storeDiscordFiles,
} from "./attachment-inbox.js";
import { splitMessageAttachments } from "./message-attachments.js";
import { appendDiscordEmbedContext, extractDiscordEmbedIngress } from "./embed-ingress.js";
import type { ConversationIngressDecision, ConversationIngressPort } from "./conversation-ingress.js";
import type { InputAuthority, InputAuthorityResolver } from "../staff/owner-principal.js";
import {
  HELD_INPUT_DISCARDED_REPLY,
  HELD_INPUT_MISSING_REPLY,
  HELD_INPUT_REPLY,
  HELD_INPUT_UNAVAILABLE_REPLY,
  OWNER_ONLY_OPERATION_REPLY,
  decideConversationInput,
  inputAuthorityOf,
  parseHoldCommand,
  readSessionAccount,
  isRegisteredConsultRequester,
} from "../conversation-hold/hold-policy.js";
import type { HeldInput, HeldInputStore, HeldInputTarget } from "../conversation-hold/held-input-store.js";
import { buildAdoptedInputText } from "../conversation-hold/adopted-input-frame.js";
import { hqSiteRouteDenialMessage, type FederationIngressRouteResult } from "../federation/site-actor.js";
import type { Awaitable } from "../shared/awaitable.js";

const COMMAND_LIST_KEYWORD = "コマンドリスト";
const ACCEPTED_INJECT_REACTION = "✅";
const COMMAND_LIST_TEXT = [
  "使用可能コマンド一覧",
  "- session channel では通常メッセージ送信 = inject",
  "- /spawn: 新規セッション起動",
  "- /stat: 現在ステータス表示",
  "- /prs: PR キュー表示",
  "- /mmtask: Memoria タスク検索",
  "- /projects: プロジェクトコード一覧",
  "- /co-goal / /co-compaction / /co-relictor: セッション制御",
  "- /ch_name / /co-clean: Discord surface 管理",
  "- /confirm: develop 確認フロー",
  "- /ex-run / /ex-reboot: Excubitor 経由のサービス操作",
  "- /end-session: セッション終了",
  "- control / /control / コントロール: コントロールパネル表示",
].join("\n");

export interface IngressDeps {
  configRepo: DiscordConfigRepo;
  sessionChannelsRepo: DiscordSessionChannelsRepo;
  sessionsRepo: SessionsRepo;
  concordiaUrl: string;
  log: { info: (m: string) => void; warn: (m: string) => void };
  /** Discord CDN image persistence seam. Tests can replace filesystem/network I/O. */
  storeImages?: typeof storeDiscordImages;
  /** 画像以外の添付の保存 (テストで差し替える)。 */
  storeFiles?: typeof storeDiscordFiles;
  /**
   * 相談部屋のセッションなら、 相談者の添付の置き場所 (src/consultation/consult-attachments.ts)。 相談セッションが
   * 開けるのはこの中だけなので、 画像も画像以外もここへ保存する。 相談でなければ null (既定の置き場所)。
   */
  consultAttachmentDir?: (sessionId: string) => Awaitable<string | null>;
  /** standalone 絵文字 (🙏 等) を「直前メッセージへのリアクション」として扱うための解決系。 */
  chatRepo?: ChatRepo;
  /**
   * 人間がセッションのチャンネルへ投稿し、 それが inject として通った直後に呼ぶ。
   * 「人間が戻ってきた」の唯一の検知点で、 未回答質問の通知はここを起点にする
   * (spec/feature/approval-inbox.md §3.2)。 失敗しても inject の成否には影響させない。
   */
  onHumanReturn?: (sessionId: string, channelId: string, userId: string) => void | Promise<void>;
  messageMap?: DiscordMessageMapRepo;
  /** 巡回の投稿先チャンネルなら、 その会話を記録する chat channel (返信でない会話も取り込む)。 */
  patrolChannelFor?: (discordChannelId: string) => Promise<string | null>;
  /** リアクションワークフロー (reactions.ts と同一 runner)。 未注入なら絵文字単発はスキップ。 */
  workflow?: {
    handle(
      input: ReactionWorkflowInput,
      onAccept?: (action: WorkflowAction) => void,
      onResult?: (action: WorkflowAction, result: WorkflowResultRelay) => void,
    ): Promise<void>;
  };
  /**
   * 社員名簿の役職に基づく発火可否。 発火自体は誰でも可 (`reaction_workflow` = ヒラ社員)。
   * 指示の中身が要求する権限は runner 側 (`hasCapability`) で判定する。
   */
  isWorkflowUserAllowed?: (userId: string) => boolean;
  /** セッション終了発話の認可。未注入は deny (slash command と同じ fail-closed)。 */
  isSessionEndUserAllowed?: (userId: string) => boolean;
  /**
   * プロジェクトを持たない相談部署のセッションか (tech-consultation.md §6)。 相談では一言の「終了」も
   * 終了の指示として読み、 相談者本人も自分の相談を終えられる。 未注入は相談として扱わない。
   */
  isConsultSession?: (sessionId: string) => Awaitable<boolean>;
  /** Plan decisions unblock implementation/review, so require manager authority. */
  isPlanDecisionUserAllowed?: (userId: string) => boolean;
  /** ユーザ設定の 絵文字→アクション 上書き写像を live 解決する (単発絵文字の判定に使う)。 */
  resolveReactionMappings?: () => Record<string, WorkflowAction>;
  /**
   * 依頼窓口 (子会社の受付チャンネル / 本社内 desk のタスク依頼チャンネル)。 窓口チャンネルの
   * 新規メッセージはガードゲートに通し (process)、 ロック済みユーザは他チャンネルでも遮断する。
   * 子会社と desk はここでは区別しない — ゲートの通し方は同じ。
   * spec/feature/subsidiary-delegation.md §3.1 / §9。
   */
  intake?: {
    intakeChannelId: string | null;
    process: (userId: string, userLabel: string, instruction: string) => Promise<{ replyText: string }>;
    isLocked: (userId: string) => boolean | Promise<boolean>;
  };
  /** True only for a subsidiary guild; head-office desk intake remains false. */
  subsidiary?: boolean;
  /**
   * Session forum で「起動に要る情報が足りない」と聞き返したスレッドへの返信を、
   * 回答として取り込む (forum-spawn-intake.ts)。 取り込んだら true = 通常経路へ流さない。
   * 未配線なら従来どおり素通し。
   */
  handleForumSpawnIntakeReply?: (input: {
    guildId: string;
    channelId: string;
    messageId: string;
    authorId: string;
    text: string;
  }) => Promise<boolean>;
  handlePlanReply?: (
    sessionId: string,
    text: string,
    authorId: string,
  ) => Promise<{ handled: boolean; reply?: string }>;
  /**
   * ドメインレビュー投稿への返信を回答として取り込む (設計書 §8.2 C-6)。
   * 取り込んだら handled = true で通常経路へは流さない — 投稿への返信は
   * セッションへの指示ではなく、人間のレビュー回答だから。
   */
  handleDomainReviewReply?: (input: {
    messageId: string;
    authorId: string;
    text: string;
    source: string;
  }) => Promise<{
    handled: boolean;
    reply?: string;
    /** 返信に付ける Discord API の生 JSON 部品 (ドメインの選択ダイアログ、§4.2)。 */
    components?: Array<Record<string, unknown>>;
  }>;
  /**
   * Astra With Sidecar の論理会話の受付 (backend 経由)。 未配線なら従来どおり
   * 結び付いたセッションへ直接 inject する。
   */
  conversationIngress?: ConversationIngressPort;
  /** federation は Discord を import しないため、部署ルーティングだけを外から注入する。 */
  routeFederationIngress?: (input: {
    guildId: string; channelId: string; messageId: string; authorId: string; authorLabel: string; text: string; ts: number;
    appliedTagNames?: readonly string[];
  }) => FederationIngressRouteResult;
  /**
   * この発言が連合の拠点へ転送される場所 (拠点に渡したスレッド・拠点の部署) か。 送らずに確かめるだけ。
   * 持ち主でない人の発言は転送せず保留するので、 その判定に使う。 未注入なら持ち主でない人の発言は転送しない。
   */
  federationRoutesIngress?: (input: { guildId: string; channelId: string; appliedTagNames?: readonly string[] }) => boolean;
  /**
   * 発言者が持ち主から見て誰か (owner / trusted / other)。 未注入なら other (fail-closed)。
   * spec/feature/conversation-hold.md。
   */
  inputAuthority?: InputAuthorityResolver;
  /** 保留中の入力の置き場所。 未注入なら持ち主でない人の発言は渡さずに断るだけ (採用はできない)。 */
  heldInputs?: HeldInputStore;
  /**
   * 拠点へ配送したスレッドで、 その人が配送先の拠点の持ち主か (拠点が名乗った写しで判定)。 拠点行きのスレッドでは
   * 本社の持ち主の判定に代えてこれを使う (SPEC-FED-OWNER-CHECK 案 A)。 未注入なら誰も拠点の持ち主ではない。
   */
  isFederationSiteOwner?: (input: { channelId: string; userId: string }) => boolean;
}

/** 持ち主の「採用」「破棄」の返信を処理した結果。 */
type HoldCommandOutcome =
  | { kind: "none" }
  | { kind: "done" }
  | { kind: "adopted"; held: HeldInput };

export async function handleMessage(deps: IngressDeps, msg: Message): Promise<void> {
  if (msg.author.bot) {
    deps.log.info(`ingress: skip bot message channel=${msg.channelId} author=${msg.author.id}`);
    return;
  }
  if (!msg.guildId) {
    deps.log.info(`ingress: skip non-guild message channel=${msg.channelId}`);
    return;
  }
  if (
    msg.channel.type !== ChannelType.GuildText &&
    msg.channel.type !== ChannelType.PublicThread &&
    msg.channel.type !== ChannelType.PrivateThread &&
    msg.channel.type !== ChannelType.AnnouncementThread
  ) {
    deps.log.info(`ingress: skip unsupported channel type=${ChannelType[msg.channel.type] ?? msg.channel.type} channel=${msg.channelId}`);
    return;
  }
  // 持ち主が保留中の発言を採用したときは、 枠に入れた本文に差し替える (下の resolveHoldCommand)。
  let text = msg.content.trim();
  // 画像以外の添付 (PDF・文書・表・テキストなど) も受け取る。 以前は黙って捨てており、 添付だけの投稿は
  // 「空の投稿」になっていた (2026-10-23、 相談部屋で添付が届かなかった)。
  const { images: imageAttachments, files: fileAttachments } = splitMessageAttachments(msg.attachments.values());
  const embedIngress = extractDiscordEmbedIngress(msg.embeds);
  imageAttachments.push(...embedIngress.images);
  let embedContext = embedIngress.context;
  const routeChannelId = await resolveRouteChannelId(msg, deps.sessionChannelsRepo);
  const sessionRow = await deps.sessionChannelsRepo.findByChannelId(routeChannelId);
  if (!text && (!sessionRow || (imageAttachments.length === 0 && fileAttachments.length === 0 && !embedIngress.context))) {
    deps.log.info(`ingress: skip empty content channel=${msg.channelId}`);
    return;
  }

  // A reply to a domain-review post is review data, regardless of which Discord surface
  // contains the post or whether its text resembles a control command/comment. Resolve it
  // before federation, control, and intake paths can consume the message.
  const domainReviewRefId = msg.reference?.messageId;
  if (text && domainReviewRefId && deps.handleDomainReviewReply) {
    const outcome = await deps.handleDomainReviewReply({
      messageId: domainReviewRefId,
      authorId: msg.author.id,
      text,
      source: `discord:${msg.channelId}/${msg.id}`,
    }).catch((e) => {
      deps.log.warn(`ingress: domain-review reply failed message=${msg.id}: ${(e as Error).message}`);
      return { handled: false as const, reply: undefined };
    });
    if (outcome.handled) {
      deps.log.info(`ingress: domain-review reply recorded message=${msg.id} ref=${domainReviewRefId}`);
      if (outcome.reply) {
        await msg.reply({
          content: outcome.reply,
          allowedMentions: { parse: [], repliedUser: false },
          ...(outcome.components?.length
            ? { components: outcome.components as unknown as NonNullable<MessageReplyOptions["components"]> }
            : {}),
        }).catch((e) => {
          // ack は best-effort。ただし選択ダイアログを出せなかったことはログに残す
          // (回答は台帳に awaiting_choice で残り、retry で選択肢を取り直せる)。
          if (outcome.components?.length) {
            deps.log.warn(`ingress: domain-review choice dialog failed message=${msg.id}: ${(e as Error).message}`);
          }
        });
      }
      return;
    }
  }

  const authorLabel = msg.member?.nickname?.trim() || msg.author.username;
  const appliedTagNames = resolveAppliedForumTagNames(msg);
  // 本社が拠点へ配送したスレッドか。 拠点行きのスレッドでは、 持ち主の判定を「配送先の拠点の持ち主か」に置き換える
  // (本社の持ち主かどうかは問わない。 SPEC-FED-OWNER-CHECK 案 A)。 保留の採用もその拠点の持ち主だけができる。
  const toSite = Boolean(deps.routeFederationIngress
    && deps.federationRoutesIngress?.({ guildId: msg.guildId, channelId: msg.channelId, appliedTagNames }));
  // 発言者は gateway が認証した ID で判定する (本文や source の自己申告は使わない)。
  const authority: InputAuthority = toSite
    ? (deps.isFederationSiteOwner?.({ channelId: msg.channelId, userId: msg.author.id }) ? "owner" : "other")
    : inputAuthorityOf(deps.inputAuthority, "discord", msg.author.id);

  // 持ち主が保留中の発言へ「採用」「破棄」と返信した。 採用なら枠に入れた本文を持ち主の指示として流す。
  const holdCommand = await resolveHoldCommand(deps, msg, authority, text);
  if (holdCommand.kind === "done") return;
  const adopted = holdCommand.kind === "adopted" ? holdCommand.held : null;
  if (adopted) {
    text = buildAdoptedInputText(adopted);
    imageAttachments.length = 0;
    fileAttachments.length = 0;
    embedContext = "";
  }

  if (toSite && deps.routeFederationIngress) {
    if (!text) {
      // 拠点行きのスレッドの本文なしの投稿 (添付だけ) は拠点へ渡せない。 本社の会話にもしない。
      deps.log.info(`ingress: federation thread message without text ignored channel=${msg.channelId}`);
      return;
    }
    if (authority !== "owner") {
      // 拠点の持ち主でない人の発言は拠点へ転送せず保留し、 拠点の持ち主の採用を待つ。
      // 拠点のセッションの契約は本社からは分からないので、 trusted も個人契約として扱う (D8)。
      await holdInput(deps, msg, { kind: "federation" }, authority, authorLabel, text, imageAttachments.length + fileAttachments.length);
      return;
    } else {
      const federationRoute = deps.routeFederationIngress({
        guildId: msg.guildId,
        channelId: msg.channelId,
        messageId: msg.id,
        authorId: msg.author.id,
        authorLabel,
        text,
        ts: Math.floor(msg.createdTimestamp / 1000),
        appliedTagNames,
      });
      if (federationRoute.kind === "routed") {
        deps.log.info(`ingress: federation routed guild=${msg.guildId} channel=${msg.channelId}${adopted ? " (adopted held input)" : ""}`);
        return;
      }
      if (federationRoute.kind === "denied") {
        // 判定の後に拠点の名乗りが変わったなど。 拠点へも本社の会話へも渡さない (SPEC-FED-OWNER-CHECK)。
        deps.log.warn(`ingress: federation denied guild=${msg.guildId} channel=${msg.channelId} reason=${federationRoute.reason}`);
        await msg.reply({
          content: hqSiteRouteDenialMessage(federationRoute.reason, federationRoute.siteName, "この発言"),
          allowedMentions: { parse: [], repliedUser: false },
        }).catch(() => { /* best-effort */ });
        return;
      }
      // 配送したスレッドだが拠点へ渡せなかった (listener 停止など)。 本社の会話にはしない。
      deps.log.warn(`ingress: federation thread not routed guild=${msg.guildId} channel=${msg.channelId} kind=${federationRoute.kind}`);
      return;
    }
  }
  if (!toSite && text && deps.routeFederationIngress) {
    // 拠点の部署・拠点タグの場所だが、 本社が配送したスレッドではない。 どこにも渡さず、 返信もしない。
    const area = deps.routeFederationIngress({
      guildId: msg.guildId, channelId: msg.channelId, messageId: msg.id, authorId: msg.author.id, authorLabel, text,
      ts: Math.floor(msg.createdTimestamp / 1000), appliedTagNames,
    });
    if (area.kind === "dropped") {
      deps.log.info(`ingress: site area message outside delivered threads dropped guild=${msg.guildId} channel=${msg.channelId}`);
      return;
    }
  }

  // 発言者を社員名簿へ自動登録することはしない (目的の限定。 名簿は持ち主が登録したものだけ)。

  if (isControlTrigger(text)) {
    if (deps.subsidiary) {
      deps.log.warn(`ingress: control panel rejected in subsidiary guild=${msg.guildId} user=${msg.author.id}`);
      await msg.reply({
        content: "このサーバではコントロールパネルを利用できません。依頼は受付チャンネルへメッセージでどうぞ。",
        allowedMentions: { parse: [], repliedUser: false },
      }).catch(() => { /* best-effort */ });
      return;
    }
    await postControlPanel(msg.channel, deps.sessionsRepo, deps.sessionChannelsRepo);
    deps.log.info(`ingress: control panel posted (channel=${msg.channelId})`);
    return;
  }
  if (text === COMMAND_LIST_KEYWORD) {
    await msg.channel.send(COMMAND_LIST_TEXT);
    deps.log.info(`ingress: command list posted (channel=${msg.channelId})`);
    return;
  }

  if (text.startsWith("//")) {
    deps.log.info(`ingress: skip comment message channel=${msg.channelId}`);
    return;
  }

  deps.log.info(
    `ingress: routing channel=${msg.channelId} route_channel=${routeChannelId} ` +
    `type=${ChannelType[msg.channel.type] ?? msg.channel.type}`,
  );

  // 窓口: 依頼チャンネルの新規メッセージはガードゲートへ。 他チャンネルでもロック済みは遮断。
  if (deps.intake) {
    const intake = deps.intake;
    if (intake.intakeChannelId && routeChannelId === intake.intakeChannelId) {
      const userLabel = msg.member?.nickname?.trim() || msg.author.username;
      deps.log.info(`ingress: intake request channel=${msg.channelId} user=${msg.author.id}`);
      try {
        const result = await intake.process(msg.author.id, userLabel, text.slice(0, 8000));
        await msg.reply({ content: result.replyText, allowedMentions: { parse: [], repliedUser: false } });
      } catch (e) {
        deps.log.warn(`ingress: intake gate failed channel=${msg.channelId}: ${(e as Error).message}`);
        try { await msg.reply({ content: `⚠️ 内部エラーで処理できませんでした: ${(e as Error).message}`, allowedMentions: { parse: [], repliedUser: false } }); } catch {}
      }
      return;
    }
    if (await intake.isLocked(msg.author.id)) {
      deps.log.info(`ingress: locked user=${msg.author.id} channel=${msg.channelId}; blocked`);
      try { await msg.reply({ content: "🔒 ロック中のため処理できません。", allowedMentions: { parse: [], repliedUser: false } }); } catch {}
      return;
    }
  }

  // Session forum の聞き返しへの返信は、 その場で spawn を再開する回答として取り込む。
  // セッション経路 (inject) にもチャット経路にも載せない。
  if (text && deps.handleForumSpawnIntakeReply) {
    const answered = await deps.handleForumSpawnIntakeReply({
      guildId: msg.guildId,
      channelId: msg.channelId,
      messageId: msg.id,
      authorId: msg.author.id,
      text: text.slice(0, 4000),
    }).catch((e) => {
      deps.log.warn(`ingress: forum-spawn intake reply failed channel=${msg.channelId}: ${(e as Error).message}`);
      return false;
    });
    if (answered) {
      deps.log.info(`ingress: forum-spawn intake answered channel=${msg.channelId} user=${msg.author.id}`);
      return;
    }
  }

  // 単発で投稿された絵文字 (🙏 / 🫶 等) は「直前メッセージへのリアクション」と同義に扱い、
  // inject / chat には載せずリアクションワークフローへ流す (返信なら参照先を対象に取る)。
  // 該当アクションの無い単発絵文字は却下し、 通常プロンプトとしても通さない。
  if (text && deps.workflow && sessionRow?.channel_kind === "thread") {
    const reactionRoute = classifyReactionIngress({
      text,
      classify: (emoji) => getRwf().classifyReactionWorkflow(emoji, deps.resolveReactionMappings?.()),
      isStandaloneEmoji: getRwf().isStandaloneEmoji,
    });
    if (reactionRoute.kind !== "prompt" && !deps.isWorkflowUserAllowed?.(msg.author.id)) {
      deps.log.info(`ingress: workflow emoji ignored unauthorized user=${msg.author.id}`);
      return;
    }
    if (reactionRoute.kind === "workflow") {
      if (await tryEmojiWorkflow(deps, msg, reactionRoute.emoji, routeChannelId)) return;
    } else if (reactionRoute.kind === "unsupported-emoji") {
      deps.log.info(`ingress: standalone emoji "${text.trim()}" has no workflow action → reject (prompt not forwarded)`);
      return;
    }
  }

  if (sessionRow) {
    deps.log.info(
      `ingress: session channel matched route_channel=${routeChannelId} ` +
      `session=${sessionRow.session_id} status=${sessionRow.status}`,
    );
    if (sessionRow.status !== "active") {
      try {
        await msg.reply({ content: `This session is ${sessionRow.status}; inject is disabled.`, allowedMentions: { repliedUser: false } });
      } catch {}
      return;
    }
    // 発言者の判定: 持ち主は渡す。 許可した相手は別アカウントのセッションだけ渡し、 個人契約なら保留 (D8)。
    // それ以外は AI に渡さず保留する。 採用した発言は持ち主の指示なので判定済み。
    // 相談 API のセッションは、 Cc が起動のときに登録した依頼者の続きの発言を渡す。
    if (!adopted) {
      const sessionMetadata = (await deps.sessionsRepo.findSession(sessionRow.session_id))?.metadata;
      const account = readSessionAccount(sessionMetadata);
      const registeredConsultRequester = isRegisteredConsultRequester(sessionMetadata, "discord", msg.author.id);
      if (decideConversationInput({ authority, account, registeredConsultRequester }) === "hold") {
        await holdInput(
          deps,
          msg,
          { kind: "session", sessionId: sessionRow.session_id },
          authority,
          authorLabel,
          text,
          imageAttachments.length + fileAttachments.length,
        );
        return;
      }
    }
    const planReply = adopted ? undefined : await deps.handlePlanReply?.(sessionRow.session_id, text, msg.author.id);
    if (planReply?.handled) {
      if (planReply.reply) await msg.reply({ content: planReply.reply, allowedMentions: { parse: [], repliedUser: false } });
      return;
    }
    // 一言の「終了」は相談のセッションだけで拾う (相談以外で拾うと誤って終わらせる損害の方が大きい)。
    // 採用した他者の発言は終了の指示として読まない。
    const consultSession = await deps.isConsultSession?.(sessionRow.session_id) === true;
    const isEndSessionRequest = !adopted
      && (detectsEndSessionRequest(text) || (consultSession && detectsConsultEndWord(text)));
    const mayEndSession = deps.isSessionEndUserAllowed?.(msg.author.id) === true
      || (consultSession && await isSessionRequester(deps.sessionsRepo, sessionRow.session_id, msg.author.id));
    if (isEndSessionRequest && !mayEndSession) {
      deps.log.warn(
        `ingress: spoken session-end rejected unauthorized session=${sessionRow.session_id}`,
      );
      try {
        await msg.reply({
          content: OWNER_ONLY_OPERATION_REPLY,
          allowedMentions: { parse: [], repliedUser: false },
        });
      } catch { /* denial reply is best-effort */ }
      return;
    }
    // Astra With Sidecar の論理会話: 担当・世代・交代中の保留を backend が決める。
    // 会話を持たないスレッドは passthrough で従来どおり結び付いたセッションへ渡す。
    let targetSessionId = sessionRow.session_id;
    let conversationInputId: number | null = null;
    if (deps.conversationIngress && sessionRow.channel_kind === "thread" && text) {
      const decision = await deps.conversationIngress.accept({
        guildId: msg.guildId,
        threadId: msg.channelId,
        messageId: msg.id,
        authorId: msg.author.id,
        authorLabel: msg.member?.nickname?.trim() || msg.author.username,
        text,
        boundSessionId: sessionRow.session_id,
        canControlSession: deps.isSessionEndUserAllowed?.(msg.author.id) === true,
      }).catch((e): ConversationIngressDecision => {
        deps.log.warn(`ingress: conversation accept failed channel=${msg.channelId}: ${(e as Error).message}`);
        return { action: "passthrough" };
      });
      if (decision.action === "duplicate") {
        deps.log.info(`ingress: conversation duplicate message=${msg.id}`);
        return;
      }
      if (decision.action === "reject" || decision.action === "held" || decision.action === "handoff_started") {
        deps.log.info(`ingress: conversation ${decision.action} message=${msg.id} channel=${msg.channelId}`);
        if (decision.reply) {
          await msg.reply({ content: decision.reply, allowedMentions: { parse: [], repliedUser: false } })
            .catch(() => { /* notice is best-effort */ });
        }
        return;
      }
      if (decision.action === "inject") {
        targetSessionId = decision.sessionId;
        conversationInputId = decision.inputId;
        if (decision.reply) {
          await msg.reply({ content: decision.reply, allowedMentions: { parse: [], repliedUser: false } })
            .catch(() => { /* notice is best-effort */ });
        }
      }
    }
    const reportConversationDelivery = (outcome: "delivered" | "failed" | "uncertain", error: string | null) => {
      if (conversationInputId === null || !deps.conversationIngress) return;
      void deps.conversationIngress.reportDelivery(conversationInputId, outcome, error)
        .catch((e) => deps.log.warn(`ingress: conversation delivery report failed input=${conversationInputId}: ${(e as Error).message}`));
    };
    try {
      // Session channel の通常発言は /inject と等価に扱う。
      // author_label を付けて Concordia に participants 登録 + 相手PFミラーの発言者明示に使う。
      const injectAuthor = msg.member?.nickname?.trim() || msg.author.username;
      const session = await deps.sessionsRepo.findSession(targetSessionId);
      const isCodexSession = session?.provider === "codex-cli";
      let injectText = appendDiscordEmbedContext(text, embedContext);
      const consultAttachmentDir = await deps.consultAttachmentDir?.(targetSessionId) ?? null;
      const inboxRoot = consultAttachmentDir ? { inboxRoot: consultAttachmentDir } : {};
      if (imageAttachments.length > 0) {
        try {
          const imagePaths = await (deps.storeImages ?? storeDiscordImages)({
            attachments: imageAttachments,
            messageId: msg.id,
            sessionId: targetSessionId,
            ...inboxRoot,
          });
          injectText = buildDiscordImageInjectText(injectText, imagePaths);
        } catch (error) {
          const reason = publicDiscordImageError(error);
          reportConversationDelivery("failed", `image: ${reason}`);
          deps.log.warn(`ingress: image download failed session=${targetSessionId} channel=${msg.channelId}: ${reason}`);
          await msg.reply({
            content: `画像をセッションへ渡せませんでした: ${reason}`,
            allowedMentions: { parse: [], repliedUser: false },
          }).catch(() => { /* failure reply is best-effort */ });
          return;
        }
      }
      if (fileAttachments.length > 0) {
        try {
          const files = await (deps.storeFiles ?? storeDiscordFiles)({
            attachments: fileAttachments,
            messageId: msg.id,
            sessionId: targetSessionId,
            ...inboxRoot,
          });
          // codex はファイルを開く道具を持たないので、 文字のファイルは本文を指示に添える。
          injectText = buildDiscordFileInjectText(injectText, files, { inlineText: isCodexSession });
        } catch (error) {
          const reason = publicDiscordFileError(error);
          reportConversationDelivery("failed", `file: ${reason}`);
          deps.log.warn(`ingress: file download failed session=${targetSessionId} channel=${msg.channelId}: ${reason}`);
          await msg.reply({
            content: `添付ファイルをセッションへ渡せませんでした: ${reason}`,
            allowedMentions: { parse: [], repliedUser: false },
          }).catch(() => { /* failure reply is best-effort */ });
          return;
        }
      }
      const result = await injectSession({
        concordiaUrl: deps.concordiaUrl,
        sessionId: targetSessionId,
        text: injectText,
        source: `discord:${msg.author.id}:${msg.channelId}:${msg.id}`,
        authorLabel: injectAuthor,
        enterFallbackSource: isCodexSession ? "discord-enter-fallback" : undefined,
      });
      if (!result.ok) {
        // HTTP 応答がある失敗は届いていない。 通信断は届いたか分からないので uncertain。
        reportConversationDelivery(result.kind === "http" ? "failed" : "uncertain",
          result.kind === "http" ? `inject http ${result.status}` : result.message);
        if (result.kind === "http") {
          deps.log.warn(`ingress: inject failed status=${result.status} error=${result.error ?? "-"} session=${targetSessionId} channel=${msg.channelId}`);
          try {
            await msg.reply({ content: injectHttpFailureReply(result.status, result.error), allowedMentions: { repliedUser: false } });
          } catch {}
        } else {
          deps.log.warn(`ingress: inject network error session=${targetSessionId} channel=${msg.channelId}: ${result.message}`);
          try { await msg.reply({ content: `network error: ${result.message}`, allowedMentions: { repliedUser: false } }); } catch {}
        }
        return;
      }
      reportConversationDelivery("delivered", null);
      // 「セッション終了」の発言は、指示の最後で /end-session 相当まで到達させる印を付ける
      // (終了はターンが静かになってから watcher が行う)。 セッション任せだとプロセスが
      // 残り続けることがあるため。
      if (isEndSessionRequest) {
        try {
          await markEndSessionRequested(deps.sessionsRepo, targetSessionId);
          deps.log.info(`ingress: session-end requested by speech session=${targetSessionId}`);
        } catch (error) {
          deps.log.warn(`ingress: session-end mark failed session=${targetSessionId}: ${(error as Error).message}`);
        }
      }
      let acceptedReactionApplied = false;
      if (isCodexSession) {
        acceptedReactionApplied = await reactToAcceptedInject(deps, msg, targetSessionId);
      }
      // Codex は環境によって文字列 inject 後に Enter だけ追送しないと確定しない場合がある。
      // Discord session channel 経由の通常投稿では best-effort で改行 inject を追加する。
      // ✅ リアクションは「届いた」時点では付けない。 transcript が動いた
      // (= セッションが実際に読み込んで処理を始めた) タイミングで付けるため、
      // ここでは対象メッセージを保留登録するだけにする (bot の transcript.frame /
      // prompt ハンドラが takeInjectAck で取り出して付ける)。 Enter が送られず
      // 宙に浮いたケースでは transcript が動かないので ✅ が付かない = 見分けられる。
      if (!acceptedReactionApplied) {
        recordInjectAck(targetSessionId, msg.channelId, msg.id);
      }
      deps.log.info(`ingress: inject ok session=${targetSessionId} channel=${msg.channelId} user=${msg.author.id}`);
      try {
        await deps.onHumanReturn?.(targetSessionId, msg.channelId, msg.author.id);
      } catch (e) {
        deps.log.warn(`ingress: human-return notice failed session=${targetSessionId}: ${(e as Error).message}`);
      }
    } catch (e) {
      reportConversationDelivery("uncertain", (e as Error).message);
      deps.log.warn(`ingress: inject network error session=${targetSessionId} channel=${msg.channelId}: ${(e as Error).message}`);
      try { await msg.reply({ content: `network error: ${(e as Error).message}`, allowedMentions: { repliedUser: false } }); } catch {}
    }
    return;
  }

  const kind = resolveMetaKind(deps.configRepo, routeChannelId);
  if (!kind) {
    // 個別チャンネル (子会社 guild 等) の巡回投稿への返信だけを受け取る (spec/feature/patrol-chat.md)。
    const patrolReply = text
      ? await resolvePatrolChannelReply(deps, { channelId: msg.channelId, referenceMessageId: msg.reference?.messageId })
      : null;
    // 巡回の投稿先チャンネルの返信でない会話も取り込む (即応はしない。 追投稿の観測と学習に使う)。
    const patrolChannel = !patrolReply && text ? await deps.patrolChannelFor?.(msg.channelId) ?? null : null;
    if (patrolChannel) {
      try {
        const res = await fetch(`${deps.concordiaUrl}/v1/chat`, {
          method: "POST",
          headers: { "content-type": "application/json" },
          body: JSON.stringify(patrolChannelChatBody(patrolChannel, msg.channelId, {
            text, authorLabel, discordUserId: msg.author.id, discordMessageId: msg.id,
          })),
        });
        deps.log.info(`ingress: patrol channel message channel=${msg.channelId} status=${res.status}`);
      } catch (e) {
        deps.log.warn(`ingress: patrol channel message failed channel=${msg.channelId}: ${(e as Error).message}`);
      }
      return;
    }
    if (patrolReply) {
      try {
        const res = await fetch(`${deps.concordiaUrl}/v1/chat`, {
          method: "POST",
          headers: { "content-type": "application/json" },
          body: JSON.stringify(patrolReplyChatBody(patrolReply, {
            text, authorLabel, discordUserId: msg.author.id, discordMessageId: msg.id,
          })),
        });
        deps.log.info(`ingress: patrol channel reply channel=${msg.channelId} reply_to=${patrolReply.chatId} status=${res.status}`);
      } catch (e) {
        deps.log.warn(`ingress: patrol channel reply failed channel=${msg.channelId}: ${(e as Error).message}`);
      }
      return;
    }
    deps.log.info(`ingress: no routing target for route_channel=${routeChannelId}; ignored`);
    return;
  }

  const chatChannel = metaKindToChatChannel(kind);
  const author = authorLabel;
  // Discord の返信 (reference) は既知の chat 行へ結び付ける。 巡回チャットの直接返信判定に使う
  // (spec/feature/patrol-chat.md §7)。 対応が無ければ従来どおり単独の発言として送る。
  const inReplyTo = await resolveMetaReplyTarget(deps, msg);
  try {
    const res = await fetch(`${deps.concordiaUrl}/v1/chat`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        channel: chatChannel satisfies ChatChannel,
        text: text.slice(0, 2000),
        author_label: author,
        ...(inReplyTo !== null ? { in_reply_to: inReplyTo } : {}),
        metadata: { source: "discord", discord_user_id: msg.author.id, discord_message_id: msg.id },
      }),
    });
    if (!res.ok) {
      deps.log.warn(`ingress: /v1/chat returned ${res.status} channel=${chatChannel} discord_channel=${msg.channelId}`);
      return;
    }
    deps.log.info(`ingress: /v1/chat ok channel=${chatChannel} discord_channel=${msg.channelId} user=${msg.author.id}`);
  } catch (e) {
    deps.log.warn(`ingress: /v1/chat failed discord_channel=${msg.channelId}: ${(e as Error).message}`);
  }
}

async function replyQuietly(deps: Pick<IngressDeps, "log">, msg: Message, content: string): Promise<void> {
  await msg.reply({ content, allowedMentions: { parse: [], repliedUser: false } })
    .catch((e) => deps.log.warn(`ingress: reply failed message=${msg.id}: ${(e as Error).message}`));
}

/**
 * 持ち主が保留中の発言へ返信で「採用」「破棄」と書いたかを見る。 持ち主でない人・返信でない発言・
 * 他の文は none (通常の経路へ)。 返信先が保留中でなければ、 その旨を返して done。
 */
async function resolveHoldCommand(
  deps: IngressDeps,
  msg: Message,
  authority: InputAuthority,
  text: string,
): Promise<HoldCommandOutcome> {
  const referenceId = msg.reference?.messageId;
  if (authority !== "owner" || !referenceId || !text) return { kind: "none" };
  const command = parseHoldCommand(text);
  if (!command) return { kind: "none" };
  const held = deps.heldInputs?.take("discord", msg.channelId, referenceId) ?? null;
  if (!held) {
    deps.log.info(`ingress: hold command without held input message=${msg.id} ref=${referenceId}`);
    await replyQuietly(deps, msg, HELD_INPUT_MISSING_REPLY);
    return { kind: "done" };
  }
  if (command === "discard") {
    deps.log.info(`ingress: held input discarded channel=${msg.channelId} ref=${referenceId}`);
    await replyQuietly(deps, msg, HELD_INPUT_DISCARDED_REPLY);
    return { kind: "done" };
  }
  deps.log.info(`ingress: held input adopted channel=${msg.channelId} ref=${referenceId} target=${held.target.kind}`);
  return { kind: "adopted", held };
}

/** 発言を AI に渡さず保留し、 発言者へ保留したことを返す。 */
async function holdInput(
  deps: IngressDeps,
  msg: Message,
  target: HeldInputTarget,
  authority: InputAuthority,
  authorLabel: string,
  text: string,
  attachmentCount: number,
): Promise<void> {
  if (!deps.heldInputs) {
    deps.log.warn(`ingress: input refused (no held-input store) channel=${msg.channelId} authority=${authority}`);
    await replyQuietly(deps, msg, HELD_INPUT_UNAVAILABLE_REPLY);
    return;
  }
  deps.heldInputs.hold({
    platform: "discord",
    channelId: msg.channelId,
    messageId: msg.id,
    target,
    authorId: msg.author.id,
    authorLabel,
    authority,
    text,
    attachmentCount,
  });
  deps.log.info(`ingress: input held channel=${msg.channelId} message=${msg.id} authority=${authority} target=${target.kind}`);
  await replyQuietly(deps, msg, HELD_INPUT_REPLY);
}

/** 起動を依頼した Discord ユーザ本人か (session metadata の discord_requester_user_id)。 */
async function isSessionRequester(sessions: SessionsRepo, sessionId: string, userId: string): Promise<boolean> {
  const metadata = (await sessions.findSession(sessionId))?.metadata;
  if (!metadata) return false;
  try {
    const requester = (JSON.parse(metadata) as Record<string, unknown>).discord_requester_user_id;
    return typeof requester === "string" && requester !== "" && requester === userId;
  } catch {
    return false;
  }
}

function resolveAppliedForumTagNames(msg: Message): string[] {
  if (msg.channel.type !== ChannelType.PublicThread || msg.channel.parent?.type !== ChannelType.GuildForum) return [];
  const byId = new Map(msg.channel.parent.availableTags.map((tag) => [tag.id, tag.name]));
  return msg.channel.appliedTags.flatMap((tagId) => {
    const name = byId.get(tagId);
    return name ? [name] : [];
  });
}

async function resolveRouteChannelId(msg: Message, sessions: DiscordSessionChannelsRepo): Promise<string> {
  if (
    msg.channel.type === ChannelType.PublicThread ||
    msg.channel.type === ChannelType.PrivateThread ||
    msg.channel.type === ChannelType.AnnouncementThread
  ) {
    // Forum mode stores the thread id itself in discord_session_channels. Legacy
    // text-channel child threads still route through their parent channel.
    if ((await sessions.findByChannelId(msg.channelId))?.channel_kind === "thread") return msg.channelId;
    return msg.channel.parentId ?? msg.channelId;
  }
  return msg.channelId;
}

async function reactToAcceptedInject(deps: IngressDeps, msg: Message, sessionId: string): Promise<boolean> {
  try {
    await msg.react(ACCEPTED_INJECT_REACTION);
    return true;
  } catch (e) {
    deps.log.warn(`ingress: accepted react failed session=${sessionId} channel=${msg.channelId}: ${(e as Error).message}`);
    return false;
  }
}

/**
 * 単発絵文字メッセージ → リアクションワークフロー。 対象 chat_messages を解決して
 * fire-and-forget で workflow.handle を呼ぶ。 対象が見つからなければ false (通常経路へ)。
 */
async function tryEmojiWorkflow(
  deps: IngressDeps,
  msg: Message,
  emoji: string,
  routeChannelId: string,
): Promise<boolean> {
  if (!deps.workflow) return false;
  const sessionRow = await deps.sessionChannelsRepo.findByChannelId(routeChannelId);
  if (sessionRow?.channel_kind !== "thread") return false;

  // chat_messages は直前投稿の本文を補うだけで、発火条件にはしない。transcript relay と
  // chat.posted は別経路なので、DB に直近行が無いセッションでも単独絵文字は有効であるべき。
  const target = await resolveEmojiTarget(deps, msg, sessionRow.session_id);
  const targetDiscordId = target ? await deps.messageMap?.findDiscordId(target.id) : null;
  const session = await deps.sessionsRepo.findSession(sessionRow.session_id);
  deps.log.info(
    `ingress: emoji "${emoji}" → reaction-workflow ` +
    `session=${sessionRow.session_id} target=${target?.id ?? "session-context"} channel=${msg.channelId}`,
  );
  void deps.workflow
    .handle(
      {
        dedupeKey: target ? `chat:${target.id}` : `discord:${msg.id}`,
        platform: "discord",
        sourceMessageId: msg.id,
        ...(targetDiscordId ? { shareSource: { channelId: msg.channelId, messageId: targetDiscordId } } : {}),
        emoji,
        userId: msg.author.id,
        messageText: target?.text ?? "",
        authorLabel: target?.author_label ?? "unknown",
        repoPath: session?.repo_path ?? null,
        sessionActive: session?.status === "active",
        sessionId: sessionRow.session_id,
      },
      (action) => {
        // 単発絵文字メッセージ自身へ「受付」リプライを返して発火を可視化する。
        void msg
          .reply({ content: getRwf().reactionAckText(action, emoji), allowedMentions: { repliedUser: false } })
          .catch((e) => deps.log.warn(`ingress: emoji ack reply failed: ${(e as Error).message}`));
      },
      (action, result) => {
        const prefix = result.ok ? "✅" : "⚠️";
        void msg
          .reply({
            content: `${prefix} ${getRwf().WORKFLOW_ACTION_HELP[action].label}\n\n${result.text}`,
            allowedMentions: { repliedUser: false },
          })
          .catch((e) => deps.log.warn(`ingress: emoji result reply failed: ${(e as Error).message}`));
      },
    )
    .catch((e) => deps.log.warn(`ingress: emoji workflow failed: ${(e as Error).message}`));
  return true;
}

/** meta channel の Discord 返信先を chat_messages.id へ解決する。 解決できなければ null。 */
export async function resolveMetaReplyTarget(deps: Pick<IngressDeps, "messageMap">, msg: Pick<Message, "reference">): Promise<number | null> {
  const refId = msg.reference?.messageId;
  if (!refId || !deps.messageMap) return null;
  return await deps.messageMap.findChatId(refId);
}

/** 単発絵文字の対象メッセージ: 返信先 → session の直近の順で補助的に解決する。 */
async function resolveEmojiTarget(deps: IngressDeps, msg: Message, sessionId: string) {
  // 1. 返信メッセージなら参照先を対象に取る (リアクションと同義の最も明示的な指定)。
  const refId = msg.reference?.messageId;
  if (refId && deps.messageMap && deps.chatRepo) {
    const id = await deps.messageMap.findChatId(refId);
    if (id != null) return deps.chatRepo.findById(id);
  }
  return (await deps.chatRepo?.latestForSession(sessionId)) ?? null;
}

export function resolveMetaKind(configRepo: DiscordConfigRepo, channelId: string): MetaChannelKind | null {
  const map = configRepo.all();
  for (const k of ["chitchat", "consultation", "houkoku", "boyaki", "system", "genius"] as const) {
    if (map[`${k}_channel_id`] === channelId) return k;
  }
  return null;
}
