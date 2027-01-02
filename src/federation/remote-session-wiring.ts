/**
 * 拠点側 remote session の配線 (連合 Phase 4)。 Cc 本体 (sessions / eventBus / spawn API) と
 * remote-session-site.ts の純粋な処理をつなぐ。
 *
 * @implements spec/feature/federation-link.md §本社からのセッション起動
 */
import { FEDERATION_LAUNCH_VIA } from "../personal-contract/launch-actor.js";
import { sessionRunsOnPersonalContract } from "../personal-contract/session-contract.js";
import type { SettingsStore } from "../admin/settings-store.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import { eventBus } from "../events.js";
import { createRemoteSessionSite, type RemoteAnswerResult, type RemoteEgressRequest, type RemoteRelayIdentity } from "./remote-session-site.js";
import { toEgressQuestion } from "./remote-question.js";
import { remoteSpawnRequestFields } from "./remote-session-payload.js";
import type { RemoteWorkspaceResolver } from "./remote-session-site.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import { createRemoteThreadRegistry, type RemoteThreadRegistry } from "./remote-thread-registry.js";
import { clearSessionMirrors, createSessionMirrorStore, SITE_SESSION_MIRRORS_KEY } from "./session-mirror-store.js";
import type { Awaitable } from "../shared/awaitable.js";

/** runtime.ts を import しないための最小ポート (module-runtime-composition-only)。 */
export interface RemoteSessionFederationPort {
  setSiteEventHandler(handler: ((payload: unknown) => void | Promise<void>) | null): void;
  requestEgress(input: RemoteEgressRequest): Promise<{ ok: boolean; error?: string }>;
  /** 拠点ロールで本社へ繋ぐ設定があるか (本社自身・連合なしでは映さない)。 */
  isSiteRole(): boolean;
  requestMirrorOpen(input: { sessionId: string; title: string; text: string }): Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }>;
}

/** 映す投稿の題名。 作業内容 → プロジェクト → 作業フォルダ名の順。 */
export function mirrorTitleOf(session: { id: string; current_task?: string | null; repo_path?: string | null; metadata: string | null }): string {
  let project: unknown = null;
  try {
    project = (JSON.parse(session.metadata ?? "{}") as Record<string, unknown>).project;
  } catch {
    project = null;
  }
  const folder = session.repo_path?.split(/[\\/]/).filter(Boolean).pop();
  const base = session.current_task?.trim() || (typeof project === "string" && project.trim()) || folder || "セッション";
  return Array.from(base.replace(/\s+/g, " ")).slice(0, 90).join("");
}

export const SITE_REMOTE_THREADS_KEY = "federation.site.remote_threads";

export function readSourceChannel(metadata: string | null): string | null {
  try {
    const value = (JSON.parse(metadata ?? "{}") as Record<string, unknown>).discord_source_channel_id;
    return typeof value === "string" && value ? value : null;
  } catch {
    return null;
  }
}

/**
 * 本社が配送したセッションなら配送 ID (本社が起動を渡したスレッドの ID) を返す (SPEC-FED-SITE-ACTIVITY)。
 * 拠点の持ち主が自分で始めたセッション (本社へ映しただけのものを含む) は null。
 */
export function hqDeliveryIdOf(metadata: string | null, registry: Pick<RemoteThreadRegistry, "find">): string | null {
  const channelId = readSourceChannel(metadata);
  return channelId && registry.find(channelId) ? channelId : null;
}

export function startRemoteSessionSite(input: {
  federation: RemoteSessionFederationPort;
  sessions: Pick<SessionsRepo, "findAllActive" | "findSession">;
  settings: Pick<SettingsStore, "get" | "transaction">;
  /** 自分自身の Cc (loopback)。 forum 起動と同じ /v1/admin/spawn-session を使う。 */
  concordiaUrl: string;
  buildPrompt(title: string, body: string, runtimeRules: readonly string[]): string;
  /** 作業場所を拠点の許可リストから選ぶ (site-workspace-env.ts)。 本社の cwd は使わない。 */
  resolveWorkspace: RemoteWorkspaceResolver;
  /** 拠点の持ち主の判定 (拠点の env)。 未注入なら本社からの起動・注入・回答をすべて断る。 */
  inputAuthority?: InputAuthorityResolver;
  /**
   * 拠点のフォーラムで持ち主が自分で始めたセッションを本社へ映すか (SPEC-FED-SITE-SESSION-MIRROR)。
   * 映すと題名と会話が本社に出るので、 拠点の持ち主が env で有効にしたときだけ (既定 OFF)。
   */
  mirrorSessions?: boolean;
  /** 通常セッションと同じ webhook 名・アイコン (SPEC-FED-SITE-FORUM-PARITY)。 */
  identityOf?(sessionId: string): Awaitable<RemoteRelayIdentity | null>;
  /** 拠点の表示名 (拠点で書かれた人の発言に添える)。 */
  siteLabel?(): string;
  /** 拠点の質問へ回答する (通常の質問カードと同じ回答処理)。 */
  answerQuestion?(input: { sessionId: string; questionId: number; optionIndexes: number[] }): Promise<RemoteAnswerResult>;
  /** 本社で書かれた返信を拠点のセッション面に出す。 */
  echoToSiteSurface?(input: { sessionId: string; authorLabel: string; text: string }): Promise<void>;
  log: { info(message: string): void; warn(message: string): void };
}): { stop(): void; isHqLaunched(sessionId: string): Awaitable<boolean> } {
  if (!input.mirrorSessions) {
    // 映すのを止めているなら、 以前に映した投稿の台帳を捨てる (本社側の投稿は配備手順で消す)。
    void clearSessionMirrors(input.settings, SITE_SESSION_MIRRORS_KEY)
      .then((cleared) => { if (cleared > 0) input.log.info(`site session mirror is off; cleared ${cleared} mirrored post record(s)`); })
      .catch((error) => input.log.warn(`site session mirror records could not be cleared: ${String(error)}`));
  }
  const site = createRemoteSessionSite({
    registry: createRemoteThreadRegistry(input.settings, SITE_REMOTE_THREADS_KEY),
    buildPrompt: input.buildPrompt,
    resolveWorkspace: input.resolveWorkspace,
    ...(input.inputAuthority ? { inputAuthority: input.inputAuthority } : {}),
    async spawn(request) {
      const response = await fetch(`${input.concordiaUrl}/v1/admin/spawn-session`, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({
          ...remoteSpawnRequestFields(request.options),
          cwd: request.cwd,
          prompt: request.prompt,
          // 連合の拠点の起動は other (spec/feature/personal-contract-auto-stop.md)。個人契約では起動しない。
          launch_via: FEDERATION_LAUNCH_VIA,
          source_discord_guild_id: request.guildId,
          source_discord_channel_id: request.channelId,
          ...(request.authorId ? { requester_discord_user_id: request.authorId } : {}),
        }),
      });
      if (response.ok) return { ok: true };
      // 拒否理由をログに残す (HTTP status だけでは原因を追えない)。
      const reason = await response.json()
        .then((json) => (json as { error?: unknown }).error, () => undefined);
      return { ok: false, error: `spawn-session HTTP ${response.status}${typeof reason === "string" ? `: ${reason}` : ""}` };
    },
    findSessionByChannel: async (channelId) =>
      (await input.sessions.findAllActive()).find((session) => readSourceChannel(session.metadata) === channelId)?.id ?? null,
    channelOfSession: async (sessionId) => readSourceChannel((await input.sessions.findSession(sessionId))?.metadata ?? null),
    // 本社から届いた返信・回答は、 個人契約のセッションへ渡さない (J7、 W3 まで)。 宛先が見つからなければ個人契約扱い。
    runsOnPersonalContract: async (sessionId) => sessionRunsOnPersonalContract(await input.sessions.findSession(sessionId)),
    inject: ({ sessionId, text, source }) => {
      eventBus.emit({ type: "session.inject", target_session_id: sessionId, text, source, ts: Math.floor(Date.now() / 1000) });
    },
    requestEgress: (request) => input.federation.requestEgress(request),
    ...(input.identityOf ? { identityOf: input.identityOf } : {}),
    ...(input.siteLabel ? { siteLabel: input.siteLabel } : {}),
    ...(input.answerQuestion ? { answerQuestion: input.answerQuestion } : {}),
    ...(input.echoToSiteSurface ? { echoToSiteSurface: input.echoToSiteSurface } : {}),
    ...(input.mirrorSessions ? { mirror: {
      store: createSessionMirrorStore(input.settings, SITE_SESSION_MIRRORS_KEY),
      sourceOf: async (sessionId) => {
        const session = await input.sessions.findSession(sessionId);
        const channelId = readSourceChannel(session?.metadata ?? null);
        return session && channelId ? { channelId, title: mirrorTitleOf(session) } : null;
      },
      isActive: async (sessionId) => (await input.sessions.findAllActive()).some((session) => session.id === sessionId),
      requestOpen: (request) => input.federation.requestMirrorOpen(request),
    } } : {}),
    log: input.log,
  });
  input.federation.setSiteEventHandler((payload) =>
    // 失敗は拠点 inbox に残して再処理させるため、握り潰さず投げ直す。
    site.handleEvent(payload).catch((error) => {
      input.log.warn(`remote session event failed: ${String(error)}`);
      throw error;
    }),
  );
  const unsubscribe = eventBus.subscribe((event) => {
    if (event.type === "session.started") {
      if (!input.federation.isSiteRole()) return;
      void site.mirrorSession(event.session_id)
        .catch((error) => input.log.warn(`remote session mirror failed: ${String(error)}`));
      return;
    }
    if (event.type === "question.posted") {
      if (!input.federation.isSiteRole()) return;
      const question = toEgressQuestion(event);
      if (!question) return;
      void site.relayQuestion({ sessionId: event.target_session_id, question })
        .catch((error) => input.log.warn(`remote session question relay failed: ${String(error)}`));
      return;
    }
    if (event.type !== "session.message" || event.op !== "create") return;
    const injectSource = event.message.metadata?.inject_source;
    return site.relaySessionMessage({
      sessionId: event.target_session_id,
      authorType: event.message.author_type,
      content: event.message.content,
      authorPlatform: event.message.author_platform,
      authorLabel: event.message.author_label,
      injectSource: typeof injectSource === "string" ? injectSource : null,
    }).catch((error) => input.log.warn(`remote session relay failed: ${String(error)}`));
  });
  return {
    stop() {
      unsubscribe();
      input.federation.setSiteEventHandler(null);
    },
    isHqLaunched: async (sessionId) => input.federation.isSiteRole() && await site.isHqLaunched(sessionId),
  };
}
