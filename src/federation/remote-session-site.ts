/**
 * 拠点側: 本社から届いた spawn / ingress を処理し、セッションの発言を本社スレッドへ返す
 * (連合 Phase 4: 本社からのセッション起動)。
 *
 * 拠点は Discord の Bot トークンを持たない。投稿はすべて連合リンクの egress 要求で
 * 本社に代行させ、本社は「その拠点に渡したスレッド」宛てだけを通す (runtime.ts)。
 *
 * @implements spec/feature/federation-link.md §本社からのセッション起動
 */
import { parseSiteEventPayload, type RemoteIngressPayload, type RemoteSpawnOptions, type RemoteSpawnPayload } from "./remote-session-payload.js";
import type { RemoteThreadRegistry } from "./remote-thread-registry.js";
import type { SessionMirrorStore } from "./session-mirror-store.js";
import type { FederationEgressQuestion } from "./protocol.js";
import { checkSiteActor, isRemoteCommandExpired, siteActorDenialMessage, type SiteActorDecision } from "./site-actor.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import { redactFederationText as redactSecrets } from "./federation-redact.js";
import type { Awaitable } from "../shared/awaitable.js";

/** 拠点の作業場所の解決 (許可リストのキー → 実在するディレクトリ)。 site-workspace-env.ts の resolver と同じ形。 */
export type RemoteWorkspaceResolver = (requestedKey: string | undefined) => Promise<{ ok: true; key: string; cwd: string } | { ok: false; error: string }>;

/** 本社へ送る発言の見た目 (通常セッションと同じ webhook 名・アイコン)。 */
export interface RemoteRelayIdentity {
  username: string;
  avatarUrl?: string;
}

export interface RemoteEgressRequest {
  guildId: string;
  channelId: string;
  text: string;
  username?: string;
  avatarUrl?: string;
  mentionRequester?: boolean;
  question?: FederationEgressQuestion;
  /** 本社メッセージに ✅ を付けてもらう (投稿はしない)。 */
  ackMessageId?: string;
}

/** 本社の質問カードで選ばれた回答を拠点の質問へ渡した結果。 */
export type RemoteAnswerResult = { ok: true } | { ok: false; error: string };

/** 本社からの返信を注入したときの inject source を覚えておく件数 (拠点の Discord 発言との区別に使う)。 */
const HQ_INJECT_SOURCE_LIMIT = 500;

/**
 * 本社から届いた返信・回答を、 拠点の個人契約のセッションへ渡さないときに本社へ返す文
 * (2026-12-06 持ち主の判断 J7。 spec/feature/federation-link.md §本社からの操作の停止)。
 */
export const SITE_HQ_INPUT_REFUSED = "拠点は本社からの操作を受け付けません（W3 まで）。このセッションへの返信と回答は、拠点の端末から行ってください。";

/** 映した投稿の最初の本文。 */
export const SITE_MIRROR_STARTER = "拠点のフォーラムで起動したセッションを映しています。この投稿への返信はそのセッションに届きます。";

/** egress 本文の 1 通あたりの文字数 (Discord 2000 と protocol の 8000 に余白を残す)。 */
export const REMOTE_RELAY_CHUNK = 1800;

export interface RemoteSessionSiteDeps {
  registry: RemoteThreadRegistry;
  /** forum 起動と同じ依頼文を組み立てる (discord/ を import しないため注入)。 */
  buildPrompt(title: string, body: string, runtimeRules: readonly string[]): string;
  /** `cwd` は拠点が許可リストから選んだ作業場所。 本社の options の project / cwd は使わない。 */
  spawn(input: { guildId: string; channelId: string; authorId: string | null; prompt: string; cwd: string; options?: RemoteSpawnOptions }): Promise<{ ok: boolean; error?: string }>;
  /**
   * 拠点の持ち主の判定 (拠点の env の `CONCORDIA_OWNER_*`)。 本社が載せた操作者をこれで照合する。
   * 未注入なら誰も持ち主ではない (起動・注入・回答をすべて断る。 fail-closed)。
   */
  inputAuthority?: InputAuthorityResolver;
  /** 現在時刻 (ミリ秒)。 指令の期限 (`expires_at`) の判定に使う。 */
  now?: () => number;
  /** 作業場所を拠点の許可リストから選ぶ。 */
  resolveWorkspace: RemoteWorkspaceResolver;
  /** そのスレッドから起動した稼働中セッション。無ければ null。 */
  findSessionByChannel(channelId: string): Awaitable<string | null>;
  /** セッション metadata の起動元スレッド。無ければ null。 */
  channelOfSession(sessionId: string): Awaitable<string | null>;
  inject(input: { sessionId: string; text: string; source: string }): void;
  /**
   * セッションが個人契約 (CLI ログイン) で動いているか。 個人契約のセッションへは、 本社から届いた返信・回答を渡さない
   * (W3 の署名付きの認可まで。 J7)。 判定は出所の文字列ではなく、 連合の経路 (ingress) から来たという事実で行う。
   */
  runsOnPersonalContract(sessionId: string): Awaitable<boolean>;
  requestEgress(input: RemoteEgressRequest): Promise<{ ok: boolean; error?: string }>;
  /** セッションの webhook 名・アイコン (SPEC-FED-SITE-FORUM-PARITY)。 未注入なら従来どおり本社の既定名で出る。 */
  identityOf?(sessionId: string): Awaitable<RemoteRelayIdentity | null>;
  /** 拠点の表示名。 拠点の Discord で書かれた人の発言を本社へ映すときの名前に添える。 */
  siteLabel?(): string;
  /** 本社の質問カードで選ばれた回答を拠点の質問へ渡す。 未注入なら選択肢名を返信として注入する。 */
  answerQuestion?(input: { sessionId: string; questionId: number; optionIndexes: number[] }): Promise<RemoteAnswerResult>;
  /** 本社で書かれた返信を拠点のセッション面 (拠点のフォーラム投稿) にも出す。 */
  echoToSiteSurface?(input: { sessionId: string; authorLabel: string; text: string }): Promise<void>;
  /** 拠点のセッションを映す投稿 (SPEC-FED-SITE-SESSION-MIRROR)。 未注入なら映さない。 */
  mirror?: {
    store: SessionMirrorStore;
    /** 映す題名。 起動元スレッドを持たないセッションは null (映さない)。 */
    sourceOf(sessionId: string): Awaitable<{ channelId: string; title: string } | null>;
    isActive(sessionId: string): Awaitable<boolean>;
    requestOpen(input: { sessionId: string; title: string; text: string }): Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }>;
    now?: () => number;
  };
  log: { info(message: string): void; warn(message: string): void };
}

export interface RemoteSessionSite {
  handleEvent(payload: unknown): Promise<void>;
  /** canonical session.message (AI 発言) を本社スレッドへ返す。 */
  relaySessionMessage(input: { sessionId: string; authorType: string; content: string; authorPlatform?: string | null; authorLabel?: string | null; injectSource?: string | null }): Promise<void>;
  /** 拠点のセッションの質問を、 本社の投稿にボタン付きカードとして出す (SPEC-FED-SITE-FORUM-PARITY)。 */
  relayQuestion(input: { sessionId: string; question: FederationEgressQuestion }): Promise<void>;
  /**
   * 本社から起動したセッションか。 メンションは起動した側にだけ付けるため、 拠点の Discord では
   * このセッションの依頼者をメンションしない (本社の投稿で本社がメンションする)。
   */
  isHqLaunched(sessionId: string): Awaitable<boolean>;
  /**
   * 拠点自身のフォーラムで起動したセッションを本社の Session フォーラムへ映す
   * (2026-10-11 neco「MELPOT側のフォーラムでspawnしていた。本社側でも投稿できるようにしてほしい」)。
   * 本社から渡されたスレッドで起動したセッションは、すでに本社に投稿があるので映さない。
   */
  mirrorSession(sessionId: string): Promise<void>;
}

/**
 * 本社から起動したセッションの作業範囲の制限文。 spawn-session は project 指定のときだけ同じ制限を付けるが、
 * 拠点は許可リストで解決した cwd で起動するので、 ここで付ける (別アカウント方針レビュー 中 8)。
 */
export function siteWorkspaceRestriction(key: string, cwd: string): string {
  return [
    "## 作業範囲の制限 (連合: 本社からの起動)",
    `このセッションは拠点の作業場所「${key}」専用です。`,
    `- 作業は cwd (${cwd}) 配下のみ。他のリポジトリ / ディレクトリの読み書き・commit・push は禁止。`,
    "- 作業場所の外の作業を指示された場合は、実行せずその旨を報告すること。",
  ].join("\n");
}

/** 本社へ出す質問カードの伏せ字 (問いと選択肢の文言・説明)。 wire の上限に収まるよう切る。 */
export function redactQuestion(question: FederationEgressQuestion): FederationEgressQuestion {
  return {
    ...question,
    prompt: redactSecrets(question.prompt).slice(0, 2_000),
    options: question.options.map((option) => ({
      label: redactSecrets(option.label).slice(0, 100),
      ...(option.description !== undefined ? { description: redactSecrets(option.description).slice(0, 100) } : {}),
    })),
  };
}

export function splitForRelay(text: string, size = REMOTE_RELAY_CHUNK): string[] {
  const chars = Array.from(text.trim());
  const chunks: string[] = [];
  for (let i = 0; i < chars.length; i += size) chunks.push(chars.slice(i, i + size).join(""));
  return chunks;
}

export function createRemoteSessionSite(deps: RemoteSessionSiteDeps): RemoteSessionSite {
  const mirrorInFlight = new Map<string, Promise<void>>();
  const nowSec = (): number => Math.floor((deps.now ?? Date.now)() / 1000);
  /**
   * 本社が載せた操作者と期限の照合。 本社の配線の誤りは止まるが、 本社そのものの乗っ取りは止まらない
   * (拠点は本社の名乗った actor を信じるしかない。 署名付きの認可 (段階 3) までの残リスク)。
   */
  const checkCommand = (payload: { actor?: RemoteSpawnPayload["actor"]; author_id: string | null; expires_at?: number }): SiteActorDecision => {
    const actor = checkSiteActor(deps.inputAuthority, payload.actor, payload.author_id);
    if (!actor.ok) return actor;
    return isRemoteCommandExpired(payload.expires_at, nowSec()) ? { ok: false, reason: "expired" } : actor;
  };
  /** 本社からの操作を断ったセッション。 断りは 1 セッションにつき 1 回だけ本社へ返す。 */
  const hqInputRefusedSessions = new Set<string>();
  /** 断った発言 (本社 message id)。 再送で同じ断りを何度も返さない。 */
  const deniedIngress = new Set<string>();
  /** 本社からの返信を注入したときの source。 拠点の Discord で書かれた発言だけを本社へ映すために区別する。 */
  const hqInjectSources = new Set<string>();
  /**
   * 本社で書かれた返信のうち、 まだ ✅ を付けていないもの (inject source → 本社メッセージ)。
   * セッションがその返信を読み込んだ (canonical の user 発言になった) ときに本社へ ✅ を頼む。
   * 通常セッションの inject ✅ (discord/inject-ack.ts) と同じく、 届いただけでは付けない。
   */
  const pendingHqAcks = new Map<string, { guildId: string; channelId: string; messageId: string }>();
  const rememberHqInject = (source: string, ack: { guildId: string; channelId: string; messageId: string }): void => {
    hqInjectSources.add(source);
    pendingHqAcks.set(source, ack);
    if (hqInjectSources.size > HQ_INJECT_SOURCE_LIMIT) hqInjectSources.delete(hqInjectSources.values().next().value!);
    if (pendingHqAcks.size > HQ_INJECT_SOURCE_LIMIT) pendingHqAcks.delete(pendingHqAcks.keys().next().value!);
  };
  const send = async (request: RemoteEgressRequest): Promise<void> => {
    const result = await deps.requestEgress(request).catch((error: unknown) => ({ ok: false, error: String(error) }));
    if (!result.ok) deps.log.warn(`remote session egress failed channel=${request.channelId}: ${result.error ?? "unknown"}`);
  };
  const notify = (guildId: string, channelId: string, text: string): Promise<void> => send({ guildId, channelId, text });
  const identityFields = async (sessionId: string): Promise<Pick<RemoteEgressRequest, "username" | "avatarUrl">> => {
    const identity = await deps.identityOf?.(sessionId) ?? null;
    if (!identity) return {};
    return { username: identity.username, ...(identity.avatarUrl ? { avatarUrl: identity.avatarUrl } : {}) };
  };

  /** 発言を返す本社の投稿。 本社から起動したスレッド → 映した投稿の順に引く。 */
  const relayTargetOf = async (sessionId: string): Promise<{ guildId: string; channelId: string } | null> => {
    const channelId = await deps.channelOfSession(sessionId);
    const entry = channelId ? deps.registry.find(channelId) : null;
    if (channelId && entry) return { guildId: entry.guildId, channelId };
    const mirrored = deps.mirror?.store.find(sessionId);
    return mirrored ? { guildId: mirrored.guildId, channelId: mirrored.channelId } : null;
  };

  /** 映した投稿への返信を受けるセッション (稼働中だけ)。 */
  const mirroredSessionOf = async (channelId: string): Promise<string | null> => {
    const sessionId = deps.mirror?.store.keyOfChannel(channelId) ?? null;
    return sessionId && await deps.mirror?.isActive(sessionId) ? sessionId : null;
  };

  const spawn = async (payload: RemoteSpawnPayload): Promise<void> => {
    // 再接続直後の再送では起動し直さない (at-least-once)。 断った起動の再送にも断りを返し直さない。
    if (!await deps.registry.record(payload.channel_id, { guildId: payload.guild_id, siteId: null, at: payload.ts * 1000 })) {
      deps.log.info(`remote spawn duplicate ignored channel=${payload.channel_id}`);
      return;
    }
    // 本社の判定を信用せず、 拠点の持ち主と照合する。 古い本社 (actor・期限が無い) と期限切れは受け付けない。
    // 断ったスレッドは台帳に残す (再送を重複として捨てる。 起動し直すときは新しい投稿で依頼する)。
    const actor = checkCommand(payload);
    if (!actor.ok) {
      deps.log.warn(`remote spawn denied channel=${payload.channel_id} reason=${actor.reason}`);
      await notify(payload.guild_id, payload.channel_id, siteActorDenialMessage(actor.reason, "セッションの起動"));
      return;
    }
    // 作業場所は拠点の許可リストから選ぶ (本社の cwd は使わない)。
    const workspace = await deps.resolveWorkspace(payload.options?.project)
      .catch((error: unknown) => ({ ok: false as const, error: String(error) }));
    if (!workspace.ok) {
      deps.log.warn(`remote spawn refused channel=${payload.channel_id}: workspace ${workspace.error}`);
      await deps.registry.forget(payload.channel_id);
      await notify(payload.guild_id, payload.channel_id, `拠点でセッションを起動しませんでした: ${workspace.error}。`);
      return;
    }
    const result = await deps.spawn({
      guildId: payload.guild_id,
      channelId: payload.channel_id,
      authorId: payload.author_id,
      prompt: `${siteWorkspaceRestriction(workspace.key, workspace.cwd)}\n\n${deps.buildPrompt(payload.title, payload.body, payload.runtime_rules)}`,
      cwd: workspace.cwd,
      ...(payload.options ? { options: payload.options } : {}),
    }).catch((error: unknown) => ({ ok: false, error: String(error) }));
    if (!result.ok) {
      deps.log.warn(`remote spawn failed channel=${payload.channel_id}: ${result.error ?? "unknown"}`);
      // 台帳に残すと、本社からの再送が「再送」扱いで捨てられ、起動し直せなくなる。
      await deps.registry.forget(payload.channel_id);
      await notify(payload.guild_id, payload.channel_id, "拠点でのセッション起動に失敗しました。拠点の Cc のログを確認してください。");
      return;
    }
    await notify(payload.guild_id, payload.channel_id, "拠点でセッションを起動しました。このスレッドへの返信はそのセッションに届きます。");
  };

  const ingress = async (payload: RemoteIngressPayload): Promise<void> => {
    if (!deps.registry.find(payload.channel_id)) return; // この拠点で起動したスレッドだけを扱う。
    // forum の最初の投稿 (message id == thread id) は spawn 側が本文として渡している。
    if (payload.message_id === payload.channel_id) return;
    // 返信の注入・質問への回答も、 拠点の持ち主の操作だけを受ける (本社の判定を信用しない)。
    const actor = checkCommand(payload);
    if (!actor.ok) {
      deps.log.warn(`remote ingress denied channel=${payload.channel_id} message=${payload.message_id} reason=${actor.reason}`);
      if (deniedIngress.has(payload.message_id)) return;
      deniedIngress.add(payload.message_id);
      if (deniedIngress.size > HQ_INJECT_SOURCE_LIMIT) deniedIngress.delete(deniedIngress.values().next().value!);
      await notify(payload.guild_id, payload.channel_id, siteActorDenialMessage(actor.reason, payload.answer ? "質問への回答" : "返信の受け渡し"));
      return;
    }
    const sessionId = (await mirroredSessionOf(payload.channel_id)) ?? await deps.findSessionByChannel(payload.channel_id);
    if (!sessionId) {
      await notify(payload.guild_id, payload.channel_id, "拠点のセッションがまだ準備中か、終了しています。少し待ってから送り直してください。");
      return;
    }
    // 拠点は本社からの操作を受け付けない (J7、 W3 まで)。 連合の経路から来た返信・回答は、 出所の名乗りによらず
    // 個人契約のセッションへ渡さない。 #183 より前に本社から起動したセッションへの返信もここで止まる。
    if (await deps.runsOnPersonalContract(sessionId)) {
      deps.log.warn(`remote ingress refused (personal contract) session=${sessionId} channel=${payload.channel_id} message=${payload.message_id}`);
      if (hqInputRefusedSessions.has(sessionId)) return;
      hqInputRefusedSessions.add(sessionId);
      if (hqInputRefusedSessions.size > HQ_INJECT_SOURCE_LIMIT) hqInputRefusedSessions.delete(hqInputRefusedSessions.values().next().value!);
      await notify(payload.guild_id, payload.channel_id, SITE_HQ_INPUT_REFUSED);
      return;
    }
    if (payload.answer && deps.answerQuestion) {
      const answered = await deps.answerQuestion({ sessionId, questionId: payload.answer.question_id, optionIndexes: payload.answer.option_indexes })
        .catch((error: unknown) => ({ ok: false as const, error: String(error) }));
      if (!answered.ok) {
        deps.log.warn(`remote question answer failed session=${sessionId} question=${payload.answer.question_id}: ${answered.error}`);
        await notify(payload.guild_id, payload.channel_id, `拠点で回答を受け付けられませんでした (${answered.error})。すでに回答済みか、質問が閉じています。`);
      }
      return;
    }
    const source = `discord:${payload.author_id}:${payload.message_id}`;
    rememberHqInject(source, { guildId: payload.guild_id, channelId: payload.channel_id, messageId: payload.message_id });
    deps.inject({ sessionId, text: payload.text, source });
    // 本社で書かれた返信を拠点のフォーラム投稿にも残し、 両方で同じ会話に見せる。
    await deps.echoToSiteSurface?.({ sessionId, authorLabel: payload.author_label, text: payload.text });
  };

  return {
    async handleEvent(raw) {
      const payload = parseSiteEventPayload(raw);
      if (!payload) return;
      if (payload.type === "spawn") await spawn(payload);
      else await ingress(payload);
    },
    async relaySessionMessage(message) {
      const target = await relayTargetOf(message.sessionId);
      if (!target) return;
      if (message.authorType === "assistant") {
        const identity = await identityFields(message.sessionId);
        // 本社へ出す本文は秘密情報を伏せる (トークン・鍵がセッションの発言に混ざっても本社の Discord に残さない)。
        for (const chunk of splitForRelay(redactSecrets(message.content))) await send({ ...target, text: chunk, ...identity });
        return;
      }
      // 本社から届いた返信をセッションが読み込んだ → 本社のメッセージに ✅ (写しは本社へ戻さない)。
      const ack = message.injectSource ? pendingHqAcks.get(message.injectSource) : undefined;
      if (ack && message.injectSource) {
        pendingHqAcks.delete(message.injectSource);
        await send({ guildId: ack.guildId, channelId: ack.channelId, text: "✅", ackMessageId: ack.messageId });
        return;
      }
      // 拠点の Discord で人が書いた発言も本社へ映す (本社から届いた返信の写しは除く)。
      if (message.authorType !== "user" || message.authorPlatform !== "discord") return;
      if (!message.injectSource || hqInjectSources.has(message.injectSource)) return;
      const label = message.authorLabel?.trim() || "拠点の利用者";
      const site = deps.siteLabel?.().trim();
      const username = Array.from(site ? `${label} (${site})` : label).slice(0, 80).join("");
      for (const chunk of splitForRelay(redactSecrets(message.content))) await send({ ...target, text: chunk, username });
    },
    async relayQuestion({ sessionId, question }) {
      const target = await relayTargetOf(sessionId);
      if (!target) return;
      const redacted = redactQuestion(question);
      await send({ ...target, text: redacted.prompt, ...(await identityFields(sessionId)), mentionRequester: true, question: redacted });
    },
    async isHqLaunched(sessionId) {
      const channelId = await deps.channelOfSession(sessionId);
      return Boolean(channelId && deps.registry.find(channelId));
    },
    async mirrorSession(sessionId) {
      const mirror = deps.mirror;
      if (!mirror || mirror.store.find(sessionId)) return;
      const pending = mirrorInFlight.get(sessionId);
      if (pending) return pending;
      const operation = (async (): Promise<void> => {
        const source = await mirror.sourceOf(sessionId);
        // 本社から渡されたスレッドで起動したものは本社に投稿がある。
        if (!source || deps.registry.find(source.channelId)) return;
        const result = await mirror.requestOpen({ sessionId, title: redactSecrets(source.title), text: SITE_MIRROR_STARTER })
          .catch((error: unknown) => ({ ok: false, error: String(error) } as { ok: boolean; guildId?: string; channelId?: string; error?: string }));
        if (!result.ok || !result.guildId || !result.channelId) {
          deps.log.warn(`site session mirror failed session=${sessionId}: ${result.error ?? "no post returned"}`);
          return;
        }
        const at = (mirror.now ?? Date.now)();
        await mirror.store.record(sessionId, { guildId: result.guildId, channelId: result.channelId, at });
        // 本社からの返信 (ingress) をこの拠点の扱いとして受けるため、スレッド台帳にも載せる。
        await deps.registry.record(result.channelId, { guildId: result.guildId, siteId: null, at });
        deps.log.info(`site session mirrored session=${sessionId} channel=${result.channelId}`);
      })();
      mirrorInFlight.set(sessionId, operation);
      try {
        await operation;
      } finally {
        if (mirrorInFlight.get(sessionId) === operation) mirrorInFlight.delete(sessionId);
      }
    },
  };
}
