/**
 * 連合ロールの組み立て (bootstrap から切り出した配線層)。
 *
 * bootstrap/core.ts は「いつ起動するか」だけを持ち、どの repo / listener /
 * クライアントをどう繋ぐかはここに閉じる (startBackend をこれ以上太らせない)。
 *
 * - 登録簿 / outbox / ライブ接続レジストリと管理 API 依存は常に作る
 *   (listener 有効化前に拠点登録 = トークン発行ができるように)。
 * - listener (本社ロール) と拠点クライアント (拠点ロール) は DB → env で opt-in。
 *   起動失敗は reportError で報告して本体を巻き込まない (連合面だけ無効のまま続行)。
 */

import type { DbPort } from "../db/port/types.js";
import type { FederationApiDeps } from "../api/federation.js";
import { makeFederationOutboxRepo } from "../db/federation-outbox-repo.js";
import { makeFederationPreservationRepo } from "../db/federation-preservation-repo.js";
import { makeFederationSitesRepo } from "../db/federation-sites-repo.js";
import { reportError } from "../errors.js";
import { createChildLogger } from "../shared/logger.js";
import type { SecretBox } from "../shared/secret-box.js";
import { readFederationEnv, type FederationEnv } from "./env.js";
import { MemorySettingsStore, type SettingsStore } from "../admin/settings-store.js";
import {
  listenerNeedsRestart,
  resolveFederationListener,
  resolveFederationSite,
  siteClientNeedsRestart,
  updateFederationListener,
  updateFederationSite,
  type FederationListenerConfig,
} from "./listener-settings.js";
import { createFederationConnections } from "./hq-connections.js";
import { createFederationConfigSnapshot, readHqStaffRoles } from "./config-snapshot.js";
import { HQ_STAFF_ROLES_KEY, serializeHqStaffRoles, type HqStaffRole } from "../staff/hq-staff-roles.js";
import { startFederationListener, type FederationListenerHandle } from "./hq-listener.js";
import { startFederationSiteClient, type FederationSiteClientHandle } from "./site-client.js";
import { authorizeEgressRequest, resolveDepartmentRoute } from "./department-routing.js";
import { resolveExplicitSite, resolveSiteFromForumTags, resolveSiteFromSiteNameTags, resolveSiteFromText, siteNameTagsOf, sitesForProject, spawnSiteChoices } from "./forum-site-routing.js";
import { createSiteProjectsStore } from "./site-projects.js";
import type { RemoteSpawnOptions } from "./remote-session-payload.js";
import { buildRemoteSpawnPayload, remoteCommandExpiresAt } from "./remote-session-payload.js";
import { createRemoteThreadRegistry, requesterMentionFor } from "./remote-thread-registry.js";
import { createInquiryService, type InquiryRequestInput } from "./inquiry-service.js";
import type { InquiryOutcome } from "./inquiry-broker.js";
import type { InquiryRunner } from "./inquiry-runner.js";
import type { DepartmentRoute } from "./department-routing.js";
import { VillaClient, type VillaPc } from "../villa/client.js";
import type {
  FederationEgressDelivery,
  FederationProposalOfferFrame,
  FederationProposalStatusFrame,
} from "./protocol.js";
import {
  evaluateSiteExecutionTarget,
  type SiteExecutionTargetOption,
  type SiteExecutionTargetReason,
} from "./site-proposal-policy.js";
import { prepareEgressDelivery } from "./egress-delivery.js";
import type { FederationSiteEgressInput } from "./site-client.js";
import { createHqSessionMirror, type MirrorPostOpener } from "./hq-session-mirror.js";
import { createSiteActivityStore } from "./site-activity-store.js";
import type { SiteActivityEntry, SiteDayActivity } from "../daily/site-activity.js";
import { checkHqSiteActor, type FederationActor, type FederationIngressRouteResult, type SiteActorDecision, type SiteActorDenial } from "./site-actor.js";
import { createSessionMirrorStore, HQ_SESSION_MIRRORS_KEY } from "./session-mirror-store.js";

export interface FederationIngressInput {
  guild_id: string;
  channel_id: string;
  message_id: string;
  author_id: string;
  author_label: string;
  text: string;
  ts: number;
  applied_tag_names?: readonly string[];
  /** 本社の質問カードで選ばれた回答 (SPEC-FED-SITE-FORUM-PARITY)。 拠点は質問へ回答として渡す。 */
  answer?: FederationIngressAnswer;
}

export interface FederationIngressAnswer {
  question_id: number;
  option_indexes: number[];
}

const log = createChildLogger("federation/runtime");

/** Villa の PC 構成はほぼ変わらないので、短い TTL で十分 (反映は次ティック)。 */
const VILLA_CACHE_TTL_MS = 60_000;

/**
 * 同じチャンネルの同じ拠点タグ警告を再報告するまでの間隔。
 *
 * 拠点タグの判定は 1 メッセージごとに走るので、素通しすると失効タグの付いた
 * スレッドで発言するたび errors チャンネルへ同じ警告が積まれる。
 */
const INGRESS_WARNING_TTL_MS = 10 * 60 * 1000;
const ingressWarningReportedAt = new Map<string, number>();

function reportIngressWarningOnce(channelId: string, warning: string): void {
  const key = `${channelId}\t${warning}`;
  const now = Date.now();
  const last = ingressWarningReportedAt.get(key);
  if (last !== undefined && now - last < INGRESS_WARNING_TTL_MS) return;
  ingressWarningReportedAt.set(key, now);
  for (const [storedKey, ts] of ingressWarningReportedAt) {
    if (now - ts >= INGRESS_WARNING_TTL_MS) ingressWarningReportedAt.delete(storedKey);
  }
  reportError("federation", warning);
}

export interface FederationRuntime {
  /** 拠点の一覧の写しを読み終えたら resolve する (それまで拠点の一覧は空に見える)。 */
  readonly ready: Promise<void>;
  /** registerCoreRoutes に渡す /v1/federation の依存 (常に供給)。 */
  apiDeps: FederationApiDeps & Required<Pick<FederationApiDeps, "siteStatus">>;
  /**
   * 設定 (DB → env) で有効化されたロール (listener / 拠点クライアント) を起動し、
   * 以後は両ロールの設定変更へ追随する (再起動不要)。
   */
  startRoles(): Promise<void>;
  /**
   * Discord ingress を担当拠点へ渡す。 拠点へ渡すべき発言で、 操作した人が拠点の持ち主でなければ渡さず `denied`
   * (本社の会話にもしない)。 拠点の扱いでなければ `none`。
   */
  routeIngress(input: FederationIngressInput): FederationIngressRouteResult;
  /**
   * その発言が拠点へ渡る場所 (本社が拠点へ配送したスレッド) か。 送らずに確かめるだけ。
   * 持ち主でない人の発言を転送せず保留するときの判定に使う (spec/feature/conversation-hold.md)。
   */
  wouldRouteIngress(input: Pick<FederationIngressInput, "guild_id" | "channel_id" | "applied_tag_names">): boolean;
  /**
   * 拠点へ配送したスレッドで、 その人が配送先の拠点の持ち主か (拠点が hello で名乗った写しで判定)。
   * 拠点行きの操作の権限は本社の持ち主かどうかではなく、 これだけで決める (SPEC-FED-OWNER-CHECK 案 A)。
   */
  isSiteOwnerForThread(input: { channelId: string; userId: string }): boolean;
  /**
   * `/spawn site:` の起動先を、 スレッドを作る前に確かめる (投稿しない・積まない)。 routeSiteSpawn と同じ判定。
   */
  checkSiteSpawn(input: { site: string; authorId: string | null }): { ok: true; siteId: string; siteName: string } | { ok: false; reason: "unknown_site" | "inactive_site" | "ambiguous_site" | "listener_unavailable" | SiteActorDenial };
  /**
   * Session forum の拠点タグ付き新規投稿を、その拠点での起動指示として渡す (Phase 4)。
   * 渡せたら拠点情報、拠点指定が無い・listener 停止中は null (本社で起動する)。
   */
  routeForumSpawn(input: {
    guildId: string;
    channelId: string;
    authorId: string | null;
    title: string;
    body: string;
    runtimeRules: readonly string[];
    appliedTagNames: readonly string[];
    /** 本社が投稿から解決したプロジェクト。 拠点は自分の許可リストのキーとして使う (場所は拠点が決める)。 */
    project?: string | null;
    /** true なら起動先を確かめるだけ (スレッドの記録も、 拠点への送信もしない)。 */
    preview?: boolean;
  }): { siteId: string; siteName: string; denied?: SiteActorDenial } | null;
  /** `/spawn site:` の補完候補 (有効な拠点)。 */
  listSpawnSites(): Array<{ siteId: string; name: string }>;
  /** project を担当する有効な拠点。 空なら本社で起動する。 */
  sitesForProject(project: string): Array<{ siteId: string; name: string }>;
  /**
   * `/spawn site:` の明示指定でその拠点に起動を渡す。 拠点の発言と返信は channelId のスレッドで中継する。
   * 解決できない・listener 停止中は理由を返し、 本社では起動しない。
   */
  routeSiteSpawn(input: {
    site: string;
    guildId: string;
    channelId: string;
    authorId: string | null;
    title: string;
    body: string;
    options: RemoteSpawnOptions;
    /** forum 起動のランタイムルールタグ。 `/spawn` は持たない。 */
    runtimeRules?: readonly string[];
  }): { ok: true; siteId: string; siteName: string } | { ok: false; reason: "unknown_site" | "inactive_site" | "ambiguous_site" | "listener_unavailable" | SiteActorDenial };
  /** Discord のタグ同期用。Villa から PC が取れなければ有効な拠点名を返す。 */
  listForumSiteTagNames(): Promise<string[]>;
  /** 拠点ロール: 本社から届いた event payload の受け手。 */
  setSiteEventHandler(handler: ((payload: unknown) => void | Promise<void>) | null): void;
  /** 拠点ロール: 本社の Discord へ代行投稿を依頼する。 */
  requestEgress(input: FederationSiteEgressInput): Promise<{ ok: boolean; error?: string }>;
  /** Discord 実体を bootstrap から渡す egress ポート。 */
  setEgressExecutor(executor: ((request: FederationEgressDelivery) => Promise<{ ok: boolean; error?: string }>) | null): void;
  /** 拠点ロールで本社へ繋ぐ設定があるか。 */
  isSiteRole(): boolean;
  /** 拠点ロールの site_id (拠点ロールでなければ null)。 */
  siteId(): string | null;
  /** 拠点ロール: その日の作業記録を本社へ送る (SPEC-FED-SITE-ACTIVITY)。 link 中でなければ false。 */
  sendActivityReport(report: SiteDayActivity): boolean;
  /** 本社: 拠点から受け取った指定日の作業記録 (有効な拠点だけ)。 */
  siteActivityFor(dateIso: string): SiteActivityEntry[];
  /** 本社: 拠点の作業記録の保存期間切れ・旧形式を消す (起動時と日次)。 消した件数。 */
  sweepSiteActivity(): Promise<number>;
  /** 拠点ロール: 拠点のセッションを映す投稿を本社に立ててもらう (SPEC-FED-SITE-SESSION-MIRROR)。 */
  requestMirrorOpen(input: { sessionId: string; title: string; text: string }): Promise<{ ok: boolean; guildId?: string; channelId?: string; error?: string }>;
  /** 本社: Session フォーラムに投稿を立てる Discord ポート (bot.ts が注入)。 */
  setMirrorPostOpener(opener: MirrorPostOpener | null): void;
  /** 拠点間ワンショット調査を依頼して結果を待つ (SPEC-FED-INQUIRY)。 */
  requestInquiry(input: InquiryRequestInput): Promise<InquiryOutcome>;
  /** 依頼を受けたときの実行器 (claude -p)。 bootstrap が作業ルートを知っているので注入する。 */
  setInquiryRunner(runner: InquiryRunner | null): void;
  /** 本社: 実装カードの実行先候補 (登録済み拠点を接続状態・持ち主一致で評価して返す。段 8)。 */
  listProposalSiteTargets(): SiteExecutionTargetOption[];
  /** 本社: 指定された拠点へ提案転送できるか検証する (未接続・持ち主不一致・失効・listener 停止中は拒否)。 */
  checkProposalSiteTarget(siteId: string):
    | { ok: true; siteId: string; siteName: string }
    | { ok: false; reason: "unknown_site" | "listener_unavailable" | SiteExecutionTargetReason };
  /** 本社: 接続中の拠点へ proposal-offer フレームを送る (起動指令や本社の券は載せない)。 */
  sendProposalOffer(siteId: string, offer: Omit<FederationProposalOfferFrame, "v">): boolean;
  /** 本社: 拠点から届いた proposal-status の受け手を登録する。 */
  setHqProposalStatusHandler(handler: ((siteId: string, status: FederationProposalStatusFrame) => void) | null): void;
  /** 拠点: 本社から届いた proposal-offer の受け手を登録する。 */
  setSiteProposalOfferHandler(handler: ((offer: FederationProposalOfferFrame) => void) | null): void;
  /** 拠点: 本社へ proposal-status フレームを送る (link 中でなければ false)。 */
  sendProposalStatus(status: Omit<FederationProposalStatusFrame, "v">): boolean;
  /** 本社 listener が実際に待ち受けているポート (未起動なら null)。 */
  listenerPort(): number | null;
  stop(): void;
}

export interface FederationRuntimeOptions {
  db: DbPort;
  secretBox: SecretBox;
  /** hello / welcome で名乗るバージョン。 */
  version: string;
  /** 既定は process.env からの読み込み (設定不備は throw = fail-fast)。 */
  env?: FederationEnv;
  villaClient?: VillaClient;
  /** listener 設定の正本 (DB)。 未注入なら env のみで解決する。 */
  settings?: SettingsStore;
  /** 設定変更を拾う間隔 (ms)。 既定 10 秒。 */
  settingsPollMs?: number;
  /**
   * 拠点ロール: hello で本社へ名乗る持ち主の写し (拠点の env の `CONCORDIA_OWNER_*`、 SPEC-FED-OWNER-CHECK)。
   * 未注入なら名乗らない (本社はこの拠点へ起動・注入・回答を渡さない)。
   */
  siteOwnerIds?: () => readonly FederationActor[];
  /**
   * 本社ロール: 本社の持ち主の一覧 (段 8: 実装カードの実行先に選べる拠点を「接続中かつ持ち主一致」に絞る)。
   * 未注入・空ならどの拠点も選択不可 (fail-closed)。
   */
  hqOwnerIds?: () => readonly FederationActor[];
  /** 拠点ロール: オフライン設定キャッシュの保存先 (テスト隔離用)。 */
  configCachePath?: string;
}

export function createFederationRuntime(opts: FederationRuntimeOptions): FederationRuntime {
  const env = opts.env ?? readFederationEnv(process.env, {
    // listener の port は DB が補えるため、複合検証は解決後に行う。
    deferListenerPortValidation: Boolean(opts.settings),
  });
  const sites = makeFederationSitesRepo(opts.db, opts.secretBox);
  const outbox = makeFederationOutboxRepo(opts.db, {
    maxRows: env.outboxMaxRows,
    ttlSec: env.outboxTtlSec,
  });
  // 情報保全台帳 (migration 192): 本社ロールでは受領台帳、拠点ロールでは
  // inbox / outbox として使う。本社停止・リンク断でも拠点側で失わない。
  const preservation = makeFederationPreservationRepo(opts.db);
  const connections = createFederationConnections();
  let listener: FederationListenerHandle | null = null;
  /** 実際に待ち受けている bind 先 (未起動なら null)。 設定との差分判定に使う。 */
  let listenerBinding: { host: string; port: number } | null = null;
  let listenerPoll: ReturnType<typeof setInterval> | null = null;
  let listenerSync = Promise.resolve();
  let stopped = false;
  /** 実際に繋ぎに行っている拠点ロールの束縛 (未接続なら null)。 */
  let siteBinding: { hqUrl: string; siteId: string; token: string } | null = null;
  const currentSiteConfig = () =>
    opts.settings
      ? resolveFederationSite(opts.settings, env, opts.secretBox)
      : {
          hqUrl: env.hqUrl,
          siteId: env.siteId,
          token: env.siteToken,
          tokenDecryptionFailed: false,
          hasToken: Boolean(env.siteToken),
          source: { hqUrl: "env" as const, siteId: "env" as const, token: "env" as const },
        };
  const currentListenerConfig = (): FederationListenerConfig =>
    opts.settings
      ? resolveFederationListener(opts.settings, env)
      : {
          enabled: env.listenEnabled,
          port: env.listenPort,
          host: env.listenHost,
          source: { enabled: "env", port: "env", host: "env" },
        };
  const initialListenerConfig = currentListenerConfig();
  if (initialListenerConfig.enabled && initialListenerConfig.port === null) {
    throw new Error("resolved federation listener settings require a port when enabled");
  }
  let siteClient: FederationSiteClientHandle | null = null;
  let egressExecutor: ((request: FederationEgressDelivery) => Promise<{ ok: boolean; error?: string }>) | null = null;
  let siteEventHandler: ((payload: unknown) => void | Promise<void>) | null = null;
  let hqProposalStatusHandler: ((siteId: string, status: FederationProposalStatusFrame) => void) | null = null;
  let siteProposalOfferHandler: ((offer: FederationProposalOfferFrame) => void) | null = null;
  /** settings 未注入 (テスト・env のみの構成) の台帳置き場。 */
  const settingsStore: SettingsStore = opts.settings ?? new MemorySettingsStore();
  /** 本社: 拠点へ起動を渡したスレッド。 settings 未注入 (テスト) ではプロセス内だけで持つ。 */
  const hqThreads = createRemoteThreadRegistry(settingsStore, "federation.hq.remote_threads");
  /** 本社: 拠点ごとの担当プロジェクト (`/spawn` の project から起動先を決める)。 */
  const siteProjects = createSiteProjectsStore(settingsStore);
  const villa = opts.villaClient ?? new VillaClient();
  let mirrorPostOpener: MirrorPostOpener | null = null;
  const sessionMirror = createHqSessionMirror({
    threads: hqThreads,
    mirrors: createSessionMirrorStore(settingsStore, HQ_SESSION_MIRRORS_KEY),
    activeSiteName: (siteId) => {
      const site = sites.find(siteId);
      return site?.status === "active" ? site.name || site.site_id : null;
    },
    opener: () => mirrorPostOpener,
    log: { info: (message) => log.info(message), warn: (message) => log.warn(message) },
  });
  /** 本社: 拠点から受け取ったその日の作業記録 (SPEC-FED-SITE-ACTIVITY)。 */
  const siteActivity = createSiteActivityStore(settingsStore);
  const activeSiteName = (siteId: string): string | null => {
    const site = sites.find(siteId);
    return site?.status === "active" ? site.name || site.site_id : null;
  };
  let inquiryRunner: InquiryRunner | null = null;
  /**
   * 本社: 拠点が hello で名乗った持ち主の写し (SPEC-FED-OWNER-CHECK)。 プロセス内だけで持ち、 DB に残さない。
   * 切断後も次の hello まで残す (未接続の拠点へ outbox で起動を積めるように)。 本社の再起動後は名乗り直すまで空。
   */
  const siteOwners = new Map<string, readonly FederationActor[] | null>();
  /** 本社で拠点へ AI 実行系の指令を渡す前の照合 (Discord で確かめた操作者 = 拠点の持ち主)。 */
  const authorizeSiteActor = (siteId: string, authorId: string | null | undefined): SiteActorDecision =>
    checkHqSiteActor(siteOwners.get(siteId) ?? null, authorId ? { platform: "discord", user_id: authorId } : null);
  const discordActor = (authorId: string | null | undefined): FederationActor | null =>
    authorId ? { platform: "discord", user_id: authorId } : null;
  const inquiries = createInquiryService({
    role: () => listener ? { kind: "hq" } : siteClient && siteBinding ? { kind: "site", siteId: siteBinding.siteId } : { kind: "none" },
    sendToSite: (siteId, frame) => listener?.send(siteId, frame) ?? false,
    sendToHq: (frame) => siteClient?.send(frame) ?? false,
    isActiveSite: (siteId) => sites.find(siteId)?.status === "active",
    isConnected: (siteId) => connections.get(siteId) !== null,
    runner: () => inquiryRunner,
    siteOwners: (siteId) => siteOwners.get(siteId) ?? null,
    log: { info: (message) => log.info(message), warn: (message) => log.warn(message) },
  });
  let villaPcs: VillaPc[] = [];
  let villaFetchedAt = 0;
  let villaInflight: Promise<VillaPc[]> | null = null;

  /**
   * PC 一覧は Discord のレイアウト同期 (monitor / pr-queue の定期更新) から
   * 毎ティック呼ばれる。Villa が落ちていると 1 回あたりタイムアウト分待たされるので、
   * TTL と in-flight 共有で「1 ティックにつき最大 1 リクエスト」に抑える。
   */
  async function refreshVillaPcs(): Promise<VillaPc[]> {
    if (Date.now() - villaFetchedAt < VILLA_CACHE_TTL_MS) return villaPcs;
    if (villaInflight) return villaInflight;
    villaInflight = (async () => {
      try {
        const state = await villa.getState();
        villaPcs = state?.pcs ?? [];
        if (!state) log.warn("Villa state is unavailable; forum site tags are disabled");
      } catch (error) {
        villaPcs = [];
        log.warn(`Villa state fetch failed; forum site tags are disabled: ${(error as Error).message}`);
      }
      villaFetchedAt = Date.now();
      return villaPcs;
    })().finally(() => { villaInflight = null; });
    return villaInflight;
  }

  /**
   * forum の拠点タグから実行先を決める。 判定は同期に返す必要があるのでキャッシュだけを見て、
   * TTL 切れなら裏で取り直す。 Villa から PC が取れていなければ拠点名タグで解決する。
   */
  function resolveForumRoute(channelId: string, appliedTagNames: readonly string[]): DepartmentRoute | null {
    if (appliedTagNames.length === 0) return null;
    void refreshVillaPcs();
    const resolution = villaPcs.length > 0
      ? resolveSiteFromForumTags(sites.list(), villaPcs, appliedTagNames)
      : resolveSiteFromSiteNameTags(sites.list(), appliedTagNames);
    for (const warning of resolution.warnings) {
      log.warn(warning);
      reportIngressWarningOnce(channelId, warning);
    }
    return resolution.route;
  }

  /** 本社が拠点へ渡したスレッドの実行先。 拠点が失効・削除済みなら null (他の経路で決める)。 */
  function resolveThreadRoute(channelId: string): DepartmentRoute | null {
    const entry = hqThreads.find(channelId);
    if (!entry?.siteId) return null;
    return sites.find(entry.siteId)?.status === "active" ? { kind: "site", siteId: entry.siteId } : null;
  }

  /**
   * Discord の発言の転送先。 拠点へ渡すのは、 本社が拠点へ配送したスレッド (台帳にあるもの) の発言だけ。
   * 拠点タグ・拠点の部署に当たるが台帳に無い場所の発言は `dropped` (拠点へも本社の会話へも渡さない)。
   * 部署の割り当てだけで、 配送していない場所の発言まで拠点のセッションへ流さない。
   */
  function resolveIngressRoute(input: Pick<FederationIngressInput, "guild_id" | "channel_id" | "applied_tag_names">): DepartmentRoute | { kind: "dropped" } {
    const threadRoute = resolveThreadRoute(input.channel_id);
    if (threadRoute) return threadRoute;
    const areaRoute = resolveForumRoute(input.channel_id, input.applied_tag_names ?? []) ?? resolveDepartmentRoute(sites, input.guild_id);
    return areaRoute.kind === "site" ? { kind: "dropped" } : areaRoute;
  }

  /** 依頼文で名指しされた拠点。 曖昧なら本社へ退避して warn する。 */
  function resolveTextRoute(channelId: string, title: string, body: string): DepartmentRoute | null {
    const resolution = resolveSiteFromText(sites.list(), title, body);
    for (const warning of resolution.warnings) {
      log.warn(warning);
      reportIngressWarningOnce(channelId, warning);
    }
    return resolution.route;
  }

  async function startListener(host: string, port: number): Promise<void> {
    try {
      const started = await startFederationListener({
        host,
        port,
        sites,
        outbox,
        receipts: preservation,
        connections,
        hqVersion: opts.version,
        // CC-FED-T2 の逃げ道 (TLS 前段が tailnet 外から繋ぐ構成)。既定は listener 側の loopback / tailnet 制限。
        ...(env.allowAnyRemote ? { isAllowedRemote: () => true } : {}),
        createConfigSnapshot: (siteId) => {
          const site = sites.find(siteId);
          return createFederationConfigSnapshot(
            opts.db,
            site?.departments ?? [],
            { siteId, platform: site?.platform ?? null },
          );
        },
        handleEgressRequest: async (siteId, request) => {
          // その拠点へ起動を渡したスレッド宛ては担当サーバ設定に関係なく通す (Phase 4)。
          const thread = hqThreads.find(request.channel_id);
          const authorized = thread?.siteId === siteId && thread.guildId === request.guild_id
            ? { ok: true as const }
            : authorizeEgressRequest(sites, siteId, request);
          if (!authorized.ok) {
            log.warn(`federation egress denied site=${siteId} guild=${request.guild_id}`);
            return authorized;
          }
          if (!egressExecutor) return { ok: false, error: "HQ Discord egress is unavailable" };
          // メンションは起動した側にだけ付ける: 本社から起動したスレッドの依頼者だけを本社が選ぶ。
          const mentionUserId = requesterMentionFor(thread, request);
          return egressExecutor(prepareEgressDelivery(request, mentionUserId));
        },
        handleMirrorOpen: (siteId, request) => sessionMirror.open(siteId, request),
        recordSiteOwners: (siteId, owners) => {
          siteOwners.set(siteId, owners);
          if (!owners || owners.length === 0) log.warn(`federation site ${siteId} declared no owner; spawns, replies and answers are not routed to it`);
        },
        handleActivityReport: (siteId, report) => {
          // 失効・停止中の拠点の記録は日報に載せない。
          const siteName = activeSiteName(siteId);
          if (!siteName) {
            log.warn(`federation activity report ignored for inactive site=${siteId}`);
            return;
          }
          // 本社がその拠点へ配送したスレッドの記録だけを残す (拠点の申告をそのまま信じない。 SPEC-FED-SITE-ACTIVITY)。
          const deliveries = report.deliveries.filter((delivery) => hqThreads.find(delivery.delivery_id)?.siteId === siteId);
          if (deliveries.length < report.deliveries.length) {
            log.warn(`federation activity report dropped ${report.deliveries.length - deliveries.length} unknown deliveries site=${siteId}`);
          }
          void siteActivity.record(siteId, siteName, {
            date_iso: report.date_iso,
            generated_at: report.generated_at,
            // 上限で切られた分 (照合できない) は数だけ残し、 照合で落としたものは数からも除く。
            delivery_count: Math.max(deliveries.length, report.delivery_count - (report.deliveries.length - deliveries.length)),
            deliveries,
          })
            .then(() => log.info(`federation activity report received site=${siteId} date=${report.date_iso} deliveries=${deliveries.length}`))
            .catch((error) => log.warn(`federation activity report store failed site=${siteId}: ${(error as Error).message}`));
        },
        handleInquiryRequest: (siteId, request) => inquiries.onSiteRequest(siteId, request),
        handleInquiryResult: (siteId, result) => inquiries.onSiteResult(siteId, result),
        handleProposalStatus: (siteId, status) => {
          if (!activeSiteName(siteId)) {
            log.warn(`federation proposal status ignored for inactive site=${siteId}`);
            return;
          }
          hqProposalStatusHandler?.(siteId, status);
        },
      });
      if (stopped) {
        started.close();
        return;
      }
      listener = started;
      listenerBinding = { host, port };
      log.info(`federation listener started on ${host}:${port}`);
    } catch (e) {
      listener = null;
      listenerBinding = null;
      log.error({ err: (e as Error).message }, "federation listener failed to start");
      reportError("federation", `連合 listener の起動に失敗しました (${host}:${port}): ${(e as Error).message}`);
    }
  }

  function stopListener(): void {
    if (!listener) return;
    try {
      listener.close();
    } catch (e) {
      log.warn(`federation listener close failed: ${(e as Error).message}`);
    }
    listener = null;
    listenerBinding = null;
    log.info("federation listener stopped");
  }

  /**
   * 設定 (DB → env) と実際の待ち受け状態を突き合わせて張り替える。
   *
   * 設定変更を再起動なしで効かせるための唯一の経路。 起動失敗時は listenerBinding を
   * 立てないので、 次のティックで同じ設定のまま再試行される (ポートが空くまで待てる)。
   */
  async function applyListenerConfig(): Promise<void> {
    if (stopped) return;
    const desired = currentListenerConfig();
    switch (listenerNeedsRestart(listenerBinding, desired)) {
      case "start":
        await startListener(desired.host, desired.port!);
        return;
      case "stop":
        stopListener();
        return;
      case "restart":
        stopListener();
        await startListener(desired.host, desired.port!);
        return;
      default:
        return;
    }
  }

  /** API 更新と poll が重なっても bind/close を直列化し、二重 listener を作らない。 */
  function syncListener(): Promise<void> {
    listenerSync = listenerSync.then(applyListenerConfig, applyListenerConfig);
    return listenerSync;
  }

  function startSiteClient(binding: { hqUrl: string; siteId: string; token: string }): void {
    try {
      siteClient = startFederationSiteClient({
        hqUrl: binding.hqUrl,
        siteId: binding.siteId,
        token: binding.token,
        siteVersion: opts.version,
        platform: process.platform === "win32" || process.platform === "darwin" ? process.platform : undefined,
        // 拠点の持ち主の写しを名乗る (本社はこれで起動・注入・回答を照合する。 SPEC-FED-OWNER-CHECK)。
        ...(opts.siteOwnerIds ? { ownerIds: opts.siteOwnerIds } : {}),
        ...(opts.configCachePath ? { configCachePath: opts.configCachePath } : {}),
        // 本社からの spawn / ingress (Phase 4)。 受け手未登録なら読み捨てる。
        // 処理の成否は inbox の処理済み判定に使うので Promise をそのまま返す。
        onEvent: (payload) => siteEventHandler?.(payload),
        preservation,
        // 本社の名簿の役職を拠点の権限判定へ渡す (SPEC-FED-STAFF-ROLES)。 古い本社は送らないので空になる。
        onConfig: (config) => storeHqStaffRoles(config.staff_roles ?? []),
        onInquiryRequest: (request) => inquiries.onHqRequest(request),
        onInquiryResult: (result) => inquiries.onHqResult(result),
        onProposalOffer: (offer) => siteProposalOfferHandler?.(offer),
        onUnlinked: () => inquiries.failAll("HQ link closed before the inquiry completed"),
      });
      siteBinding = binding;
      // query/path に資格情報相当が含まれていてもログへ出さない。
      log.info(`federation site client started site=${binding.siteId} hq_origin=${new URL(binding.hqUrl).origin}`);
    } catch (e) {
      siteBinding = null;
      log.error({ err: (e as Error).message }, "federation site client failed to start");
      reportError("federation", `連合クライアントの起動に失敗しました: ${(e as Error).message}`);
    }
  }

  /**
   * 本社: 名簿の役職が変わったら、つながっている拠点へ設定を配り直す (SPEC-FED-STAFF-ROLES)。
   * 拠点はつながった時点で最新の設定を受け取るので、ここで送るのは変化があったときだけ。
   */
  let staffRolesSignature: string | null = null;
  async function redistributeOnStaffRoleChange(): Promise<void> {
    const running = listener;
    if (!running) {
      staffRolesSignature = null;
      return;
    }
    const signature = JSON.stringify(await readHqStaffRoles(opts.db));
    const previous = staffRolesSignature;
    staffRolesSignature = signature;
    if (previous === null || previous === signature) return;
    for (const site of sites.list()) {
      if (site.status === "active" && await running.sendConfigUpdate(site.site_id)) {
        log.info(`federation staff roles redistributed site=${site.site_id}`);
      }
    }
  }

  function storeHqStaffRoles(roles: readonly HqStaffRole[]): void {
    if (!opts.settings) return;
    void opts.settings.set(HQ_STAFF_ROLES_KEY, serializeHqStaffRoles(roles))
      .catch((error) => log.warn({ err: (error as Error).message }, "federation staff roles store failed"));
  }

  function stopSiteClient(): void {
    if (!siteClient) return;
    siteClient.stop();
    siteClient = null;
    siteBinding = null;
    // 本社とのつながりを外したら、本社の役職も権限判定に使わない。
    storeHqStaffRoles([]);
    log.info("federation site client stopped");
  }

  /** 拠点ロールの設定と実接続を突き合わせて張り替える (listener と同じ扱い)。 */
  function syncSiteClient(): void {
    if (stopped) return;
    const desired = currentSiteConfig();
    if (desired.tokenDecryptionFailed) {
      warnSiteTokenDecryptionFailureOnce();
    } else {
      siteTokenDecryptionFailureWarned = false;
    }
    const incomplete = Boolean(desired.hqUrl || desired.siteId || desired.token)
      && !(desired.hqUrl && desired.siteId && desired.token);
    if (incomplete) warnIncompleteSiteConfigOnce(desired);
    else incompleteSiteWarned = "";
    switch (siteClientNeedsRestart(siteBinding, desired)) {
      case "start":
        startSiteClient({ hqUrl: desired.hqUrl!, siteId: desired.siteId!, token: desired.token! });
        return;
      case "stop":
        stopSiteClient();
        return;
      case "restart":
        stopSiteClient();
        startSiteClient({ hqUrl: desired.hqUrl!, siteId: desired.siteId!, token: desired.token! });
        return;
      default:
        return;
    }
  }

  let incompleteSiteWarned = "";
  let siteTokenDecryptionFailureWarned = false;
  function warnSiteTokenDecryptionFailureOnce(): void {
    if (siteTokenDecryptionFailureWarned) return;
    siteTokenDecryptionFailureWarned = true;
    log.warn("stored federation site token cannot be decrypted; using the configured env fallback if present");
    reportError("federation", "保存済みの連合拠点トークンを復号できません。暗号鍵またはトークン設定を確認してください");
  }

  function warnIncompleteSiteConfigOnce(desired: { hqUrl: string | null; siteId: string | null; token: string | null }): void {
    const missing = [
      desired.hqUrl ? null : "hq_url",
      desired.siteId ? null : "site_id",
      desired.token ? null : "token",
    ].filter((value): value is string => value !== null).join(", ");
    if (incompleteSiteWarned === missing) return;
    incompleteSiteWarned = missing;
    log.warn(`federation site client disabled; missing ${missing}`);
  }

  return {
    ready: sites.ready,
    apiDeps: {
      sites,
      outbox,
      connections,
      siteProjects,
      listenerEnabled: currentListenerConfig().enabled,
      disconnectSite: (siteId, code) => {
        // 失効した拠点の持ち主の写しは捨てる (再登録しても、 名乗り直すまで渡さない)。
        siteOwners.delete(siteId);
        listener?.disconnect(siteId, code);
      },
      redistributeConfig: async (siteId) => await listener?.sendConfigUpdate(siteId) ?? false,
      requestInquiry: (input) => inquiries.request(input),
      listenerStatus: () => ({ config: currentListenerConfig(), running: listenerBinding }),
      siteStatus: () => {
        const { token: _token, tokenDecryptionFailed: _tokenError, ...config } = currentSiteConfig();
        return {
          config,
          running: siteBinding ? { hqUrl: siteBinding.hqUrl, siteId: siteBinding.siteId } : null,
        };
      },
      updateSite: async (patch) => {
        if (!opts.settings) return { ok: false, error: "site settings store is not configured" };
        const result = await updateFederationSite(opts.settings, opts.secretBox, patch);
        if (!result.ok) return result;
        syncSiteClient();
        const { token: _token, tokenDecryptionFailed: _tokenError, ...config } = currentSiteConfig();
        return {
          ok: true,
          config,
          running: siteBinding ? { hqUrl: siteBinding.hqUrl, siteId: siteBinding.siteId } : null,
        };
      },
      updateListener: async (patch) => {
        if (!opts.settings) return { ok: false, error: "listener settings store is not configured" };
        const result = await updateFederationListener(opts.settings, env, patch);
        if (!result.ok) return result;
        // 待たせてでもここで張り替える — 応答が返った時点の状態を返せるようにする。
        await syncListener();
        return { ok: true, config: currentListenerConfig(), running: listenerBinding };
      },
    },
    async startRoles() {
      // 拠点の写しを読み終えてから振り分けを始める。
      await sites.ready;
      if (stopped) return;
      // Villa が落ちていても起動を待たせない (拠点タグ無しで degrade する)。
      void refreshVillaPcs();
      await syncListener();
      syncSiteClient();
      // 設定変更 (WebUI / API) を再起動なしで拾う。 env のみ構成でも害は無い (差分ゼロ)。
      if (opts.settings && listenerPoll === null) {
        listenerPoll = setInterval(() => {
          void syncListener().catch((error) => {
            log.error({ err: (error as Error).message }, "federation listener settings sync failed");
          });
          try {
            syncSiteClient();
          } catch (error) {
            log.error({ err: (error as Error).message }, "federation site settings sync failed");
          }
          void redistributeOnStaffRoleChange().catch((error) => {
            log.warn({ err: (error as Error).message }, "federation staff roles redistribution failed");
          });
        }, opts.settingsPollMs ?? 10_000);
        listenerPoll.unref?.();
      }
    },
    routeIngress(input) {
      const route = resolveIngressRoute(input);
      if (route.kind === "dropped") return { kind: "dropped" };
      if (route.kind !== "site" || !listener) return { kind: "none" };
      // 拠点の持ち主の発言・回答だけを渡す。 それ以外は本社の会話にもせず止める (拠点でも同じ照合をする)。
      const actor = authorizeSiteActor(route.siteId, input.author_id);
      if (!actor.ok) {
        log.warn(`federation ingress denied site=${route.siteId} channel=${input.channel_id} reason=${actor.reason}`);
        return { kind: "denied", reason: actor.reason, siteName: activeSiteName(route.siteId) ?? route.siteId };
      }
      // 積むのは待たない (届いた順に口が並べて書く)。 失敗は記録する。
      void listener.enqueue(route.siteId, {
        type: "ingress",
        ...input,
        actor: discordActor(input.author_id),
        expires_at: remoteCommandExpiresAt(Math.floor(Date.now() / 1000)),
      }).catch((error) => log.warn(`federation ingress enqueue failed site=${route.siteId}: ${(error as Error).message}`));
      return { kind: "routed" };
    },
    wouldRouteIngress(input) {
      return resolveIngressRoute(input).kind === "site" && Boolean(listener);
    },
    isSiteOwnerForThread(input) {
      const route = resolveThreadRoute(input.channelId);
      return route?.kind === "site" && authorizeSiteActor(route.siteId, input.userId).ok;
    },
    checkSiteSpawn(input) {
      const resolved = resolveExplicitSite(sites.list(), input.site);
      if (!resolved.ok) return resolved;
      if (!listener) return { ok: false, reason: "listener_unavailable" };
      const actor = authorizeSiteActor(resolved.siteId, input.authorId);
      return actor.ok ? resolved : { ok: false, reason: actor.reason };
    },
    routeForumSpawn(input) {
      // 拠点タグが無ければ、 依頼文の名指し (「<拠点>で ...」 / `@<拠点>`) で決める。 タグを優先する。
      const route = resolveForumRoute(input.channelId, input.appliedTagNames) ?? resolveTextRoute(input.channelId, input.title, input.body);
      if (route?.kind !== "site" || !listener) return null;
      if (input.preview) return { siteId: route.siteId, siteName: activeSiteName(route.siteId) ?? route.siteId };
      const actor = authorizeSiteActor(route.siteId, input.authorId);
      if (!actor.ok) {
        log.warn(`federation forum spawn denied site=${route.siteId} channel=${input.channelId} reason=${actor.reason}`);
        return { siteId: route.siteId, siteName: activeSiteName(route.siteId) ?? route.siteId, denied: actor.reason };
      }
      const { project, preview: _preview, ...spawnInput } = input;
      const running = listener;
      // スレッドを記録してから積む (拠点の返信の照合が、 記録より先に届いた起動の返信を弾かないように)。
      void (async () => {
        await hqThreads.record(input.channelId, { guildId: input.guildId, siteId: route.siteId, at: Date.now(), ...(input.authorId ? { requesterId: input.authorId } : {}) });
        await running.enqueue(route.siteId, buildRemoteSpawnPayload({
          ...spawnInput,
          ...(project ? { options: { project } } : {}),
          actor: discordActor(input.authorId),
          ts: Math.floor(Date.now() / 1000),
        }));
      })().catch((error) => log.warn(`federation forum spawn enqueue failed site=${route.siteId}: ${(error as Error).message}`));
      const site = sites.find(route.siteId);
      return { siteId: route.siteId, siteName: site?.name ?? route.siteId };
    },
    listSpawnSites() {
      return spawnSiteChoices(sites.list());
    },
    sitesForProject(project) {
      return sitesForProject(sites.list(), siteProjects.all(), project);
    },
    routeSiteSpawn(input) {
      const resolved = resolveExplicitSite(sites.list(), input.site);
      if (!resolved.ok) return resolved;
      if (!listener) return { ok: false, reason: "listener_unavailable" };
      const actor = authorizeSiteActor(resolved.siteId, input.authorId);
      if (!actor.ok) {
        log.warn(`federation site spawn denied site=${resolved.siteId} channel=${input.channelId} reason=${actor.reason}`);
        return { ok: false, reason: actor.reason };
      }
      const running = listener;
      // スレッドを記録してから積む (routeForumSpawn と同じ)。
      void (async () => {
        await hqThreads.record(input.channelId, { guildId: input.guildId, siteId: resolved.siteId, at: Date.now(), ...(input.authorId ? { requesterId: input.authorId } : {}) });
        await running.enqueue(resolved.siteId, buildRemoteSpawnPayload({
          guildId: input.guildId,
          channelId: input.channelId,
          authorId: input.authorId,
          title: input.title,
          body: input.body,
          runtimeRules: input.runtimeRules ?? [],
          options: input.options,
          actor: discordActor(input.authorId),
          ts: Math.floor(Date.now() / 1000),
        }));
      })().catch((error) => log.warn(`federation site spawn enqueue failed site=${resolved.siteId}: ${(error as Error).message}`));
      return resolved;
    },
    async listForumSiteTagNames() {
      const pcs = await refreshVillaPcs();
      // Villa から PC が取れない構成では拠点名をそのままタグにする。
      if (pcs.length === 0) return siteNameTagsOf(sites.list());
      const activePcIds = new Set(sites.list()
        .filter((site) => site.status === "active" && site.villa_pc_id)
        .map((site) => site.villa_pc_id));
      return pcs.filter((pc) => activePcIds.has(pc.id)).map((pc) => pc.name);
    },
    setEgressExecutor(executor) {
      egressExecutor = executor;
    },
    setSiteEventHandler(handler) {
      siteEventHandler = handler;
    },
    isSiteRole() {
      return Boolean(siteClient && siteBinding);
    },
    siteId() {
      return siteClient && siteBinding ? siteBinding.siteId : null;
    },
    sendActivityReport(report) {
      if (!siteClient || !siteBinding) return false;
      return siteClient.send({
        type: "activity-report",
        date_iso: report.date_iso,
        generated_at: report.generated_at,
        delivery_count: report.delivery_count,
        deliveries: report.deliveries,
      });
    },
    sweepSiteActivity() {
      return siteActivity.sweep();
    },
    siteActivityFor(dateIso) {
      return siteActivity.listForDate(dateIso).filter((entry) => activeSiteName(entry.site_id) !== null);
    },
    async requestMirrorOpen(input) {
      if (!siteClient) return { ok: false, error: "federation site link is not configured" };
      const result = await siteClient.requestMirrorOpen(input);
      return result.ok
        ? { ok: true, ...(result.guild_id ? { guildId: result.guild_id } : {}), ...(result.channel_id ? { channelId: result.channel_id } : {}) }
        : { ok: false, error: result.error ?? "mirror rejected" };
    },
    setMirrorPostOpener(opener) {
      mirrorPostOpener = opener;
    },
    async requestEgress(input) {
      if (!siteClient) return { ok: false, error: "federation site link is not configured" };
      const result = await siteClient.requestEgress(input);
      return result.ok ? { ok: true } : { ok: false, error: result.error ?? "egress rejected" };
    },
    requestInquiry(input) {
      return inquiries.request(input);
    },
    setInquiryRunner(runner) {
      inquiryRunner = runner;
    },
    listProposalSiteTargets() {
      const hqOwners = opts.hqOwnerIds?.() ?? [];
      return sites.list()
        .slice()
        .sort((a, b) => a.site_id.localeCompare(b.site_id))
        .map((site) =>
          evaluateSiteExecutionTarget({
            site,
            connected: Boolean(listener) && connections.get(site.site_id) !== null,
            hqOwners,
            siteOwners: siteOwners.get(site.site_id) ?? null,
          }),
        );
    },
    checkProposalSiteTarget(siteId) {
      const site = sites.find(siteId);
      if (!site) return { ok: false, reason: "unknown_site" };
      if (!listener) return { ok: false, reason: "listener_unavailable" };
      const evaluated = evaluateSiteExecutionTarget({
        site,
        connected: connections.get(site.site_id) !== null,
        hqOwners: opts.hqOwnerIds?.() ?? [],
        siteOwners: siteOwners.get(site.site_id) ?? null,
      });
      if (!evaluated.selectable) {
        return { ok: false, reason: evaluated.reason ?? "site_disconnected" };
      }
      return { ok: true, siteId: site.site_id, siteName: site.name || site.site_id };
    },
    sendProposalOffer(siteId, offer) {
      return listener?.send(siteId, offer) ?? false;
    },
    setHqProposalStatusHandler(handler) {
      hqProposalStatusHandler = handler;
    },
    setSiteProposalOfferHandler(handler) {
      siteProposalOfferHandler = handler;
    },
    sendProposalStatus(status) {
      if (!siteClient || !siteBinding) return false;
      return siteClient.send(status);
    },
    listenerPort() {
      return listener?.port ?? null;
    },
    stop() {
      stopped = true;
      inquiries.failAll("federation runtime stopped");
      if (listenerPoll) { clearInterval(listenerPoll); listenerPoll = null; }
      stopSiteClient();
      stopListener();
    },
  };
}
