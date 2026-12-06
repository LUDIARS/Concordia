import { consultIntakeVoucherField } from "./consult-intake-voucher.js";
import type { DelegationTemplateLite } from "./delegation-template-cache.js";
import { forumDiscussionSpawnPolicy } from "./forum-discussion-policy.js";
import {
  forumModelChoices,
  matchExplicitForumModel,
  normalizeForumEffort,
  type ForumEffort,
  type ForumModelChoice,
  type ForumModelNick,
} from "../delegation/forum-model-selection.js";
export {
  FORUM_EFFORTS,
  FORUM_MODEL_NICKS,
  forumModelChoices,
  matchExplicitForumModel,
  normalizeForumEffort,
  type ForumEffort,
  type ForumModelChoice,
  type ForumModelNick,
} from "../delegation/forum-model-selection.js";
import type { ForumProjectTarget } from "./forum-project-code.js";
import { isProjectNameInScope } from "../subsidiary/project-scope.js";
import { canonicalTemplateCallName } from "../delegation/template-call-names.js";
import { budgetRefusalText } from "./usage-budget-notice.js";
import { sessionCapRefusalText } from "../cost/company-session-cap.js";
import { SESSION_RUNTIME_RULE_TAG_NAMES } from "./forum-template-tags.js";
import { callConcordia } from "./commands/_util.js";
import type { ForumDelegationSelectionInput, ForumDelegationSelection } from "./forum-delegation-selector.js";
import {
  hasConcordiaManagedForumTag,
  type ForumTagIdentity,
  type ForumTagState,
} from "./forum-system-tag.js";
import {
  detectMissingForumSpawnInfo,
  FORUM_SPAWN_HQ_SITE,
  forumSpawnIntakeGiveUpMessage,
  type ForumSpawnMissingField,
  type ForumSpawnSiteChoice,
} from "./forum-spawn-intake.js";
import type { SpawnSitePort } from "./spawn-site-port.js";
import { siteSpawnFailureMessage } from "./spawn-site-port.js";
import { markSiteTitle } from "../federation/forum-site-routing.js";
import { hqSiteRouteDenialMessage, type SiteActorDenial } from "../federation/site-actor.js";
import { formatForumRequestRecap } from "./request-recap.js";
import {
  buildConsultIntakeQuestion,
  resolveConsultIntake,
  type ConsultIntake,
  type ConsultIntakeDefaults,
} from "../dialogue/intake.js";
import { ownerRequestReply, type OwnerRequestNotice } from "../staff/owner-request-notice.js";

const FORUM_SPAWN_TRIGGER_PREFIX = "discord-forum";
const MAX_GUARD_ADVISORY_POST_CLAIMS = 5_000;

export interface ForumSpawnThread {
  id: string;
  guildId: string;
  parentId: string | null;
  ownerId: string | null;
  name: string;
  appliedTags: readonly string[];
  availableTags: readonly ForumTagIdentity[];
  fetchStarterMessage: () => Promise<{ content: string } | null>;
  fetchTagState: () => Promise<ForumTagState>;
  /** スレッド名の変更 (拠点へ渡したスレッドに拠点の印を付ける)。 未配線なら付けない。 */
  rename?: (name: string) => Promise<void>;
}

/**
 * spawn 実行部へ渡す投稿内容の差し替え。 不足情報の回答経路は本文だけを補完し、
 * タグは実行時に取り直す (回答の間に付け替えられたタグを取りこぼさないため)。
 */
export type ForumSpawnResult =
  | { ok: true }
  | { ok: false; error: string };

export interface GuardAdvisoryPostClaims {
  claim: (threadId: string) => boolean;
  /** 投稿に失敗した claim を解放し、次回の spawn 再入で再試行できるようにする。 */
  release: (threadId: string) => void;
}

/** プロセス生存中、スレッドごとの advisory 投稿を一度だけ確保する。 */
export function createGuardAdvisoryPostClaims(): GuardAdvisoryPostClaims {
  const claimedThreads = new Set<string>();
  const claim = (threadId: string): boolean => {
    if (claimedThreads.has(threadId)) return false;
    // 上限は雑でよい (thread id は小さく、溢れたら注記が最大 1 回増えるだけ)。
    if (claimedThreads.size >= MAX_GUARD_ADVISORY_POST_CLAIMS) claimedThreads.clear();
    claimedThreads.add(threadId);
    return true;
  };
  const release = (threadId: string): void => {
    claimedThreads.delete(threadId);
  };
  return { claim, release };
}

export interface SuppliedForumSpawnContent {
  readonly title: string;
  readonly body: string;
  readonly tagState?: ForumTagState;
  /** 不足情報の回答 (テンプレ選択メニュー) で確定した起動テンプレ。 selector を通さず使う。 */
  readonly template?: string;
  /** 不足情報の回答 (プロジェクト選択メニュー) で確定した関係プロジェクト。 registry 再解決に賭けない。 */
  readonly project?: string;
  /** モデル/Effort 質問カードで確定した起動モデル (nickname: fable / opus / sonnet / sol / terra)。 */
  readonly model?: string;
  /** モデル質問カードで選んだ effort。 未指定は provider 既定 (claude=high / codex=xhigh)。 */
  readonly effort?: string;
  /** 起動先の質問で選んだ拠点 ID (本社は FORUM_SPAWN_HQ_SITE)。 */
  readonly site?: string;
  /**
   * 聞き返しに答えて再開を押した人 (Discord が認証したユーザー)。 拠点へ渡すときの操作者にする
   * (スレッドの作成者ではない。 SPEC-FED-OWNER-CHECK)。
   */
  readonly actorUserId?: string;
}

/** 起動の入口ごとの条件。 */
export interface ForumSpawnLaunch {
  /**
   * 本社で起動してよいか (本社の持ち主か)。 false なら拠点行きの投稿だけを扱い、 拠点行きでなければ
   * 持ち主への依頼として断る。 拠点行きの権限は拠点の持ち主かだけで決める (SPEC-FED-OWNER-CHECK 案 A)。
   */
  hqAllowed?: boolean;
  /** 拠点へ渡してよいか。 タグの付け替え (ThreadUpdate) での再開は拠点へ渡さない。 */
  allowSiteRoute?: boolean;
}

/**
 * 部署フォーラムからの起動 (spec/feature/departments.md §9.3)。 Session フォーラムでは未指定。
 */
export interface ForumSpawnDepartment {
  id: string;
  name: string;
  /** 担当プロジェクト。 空ならプロジェクトを聞き返さない。 */
  projects: readonly string[];
  /** 起動既定値がテンプレートか provider を持つ (モデルを聞き返さない)。 */
  hasLaunchDefault: boolean;
  archived: boolean;
  /** ユースケースが事前ヒアリングを使う (tech-consultation.md §3)。 */
  intake?: boolean;
  /**
   * 担当プロジェクトを持たない読み取り専用の相談部署 (tech-consultation.md §6)。 子会社でもプロジェクト無しで
   * 起動し、 本文からプロジェクトを拾わない (起動は Cc が空の相談用ディレクトリに閉じ込める)。
   */
  projectless?: boolean;
}

export interface ForumSpawnDeps {
  sessionForumId: string;
  department?: ForumSpawnDepartment;
  /**
   * 事前ヒアリングの既定値 (依頼者メモの技術レベル・役職)。 部署の会社で引く。
   * 値はブロックと聞き返しの確認文にだけ使い、 ログへは出さない (CC-CONSULT-INV-05)。
   */
  consultIntakeDefaults?: (userId: string) => ConsultIntakeDefaults | null;
  /** 投稿者の Discord ロールから決まる役職 (tech-consultation.md §3.1)。 決まらなければ null。 */
  consultRoleFromDiscord?: (guildId: string, userId: string) => Promise<string | null>;
  /** 投稿者の表示名 (依頼者メモの表示名に使う)。 取れなければ null。 */
  resolveUserDisplayName?: (guildId: string, userId: string) => Promise<string | null>;
  botUserId: string;
  concordiaUrl: string;
  /**
   * このスレッドを処理している Bot インスタンス自身の子会社 (subsidiary) id。
   * 本社 Bot なら null。 spawn したセッションの metadata.subsidiary_id へ焼き込むために
   * `/v1/admin/spawn-session` へ転送する (未指定だと子会社 Bot 経由の forum spawn が本社
   * セッションとして誤帰属し、 本社/子会社の可視範囲判定 (ownsSession) が壊れる)。
   */
  subsidiaryId?: string | null;
  templates: () => Promise<DelegationTemplateLite[]>;
  /** `claude -p --model sonnet` による one-shot template selector。 */
  selectTemplate: (input: ForumDelegationSelectionInput) => Promise<ForumDelegationSelection>;
  resolveProjectTarget: (title: string, body: string) => ForumProjectTarget | null;
  /**
   * 子会社の関係プロジェクト (spec §3.4)。 `subsidiaryId` がある場合は必須で、 解決した
   * 対象プロジェクトがこの集合の外なら起動しない。 本社 Bot は指定しない (= 制限なし)。
   */
  resolveSubsidiaryProjects?: () => readonly string[];
  /**
   * Exact Discord user ID authorization for the thread owner. 起動は Cc の持ち主だけ
   * (owner-principal.ts / capability-authorization.ts)。 未配線は fail-closed。
   */
  isLaunchUserAllowed?: (userId: string) => boolean;
  /**
   * 持ち主でない人の投稿を、 持ち主への起動の依頼として通知する。 届いたら true。
   * 未配線・届かなければ「伝えた」とは返さない。
   */
  notifyOwnerRequest?: (notice: OwnerRequestNotice) => Promise<boolean>;
  /**
   * 子会社 Bot のみ: spawn 前に依頼本文を Sonnet ガード (subsidiary/gate.ts) へ通す。
   * 受付チャンネルと同じく「出張先からの人間の作業指示は必ずガードを通す」
   * (spec/feature/subsidiary-delegation.md §3.1) を forum spawn にも適用する。
   * ロック/予算超過/ガード失敗は ok:false で停止、有効な Sonnet deny 所見は
   * ok:true + advisoryText
   * (スレッドへ注記して起動は継続 — 起動判断は権限者のもの、2026-09-02 neco 指示)。
   * 未配線 (本社 Bot) はガード無しで従来どおり。
   */
  guardInstruction?: (input: { userId: string; userLabel: string; instruction: string })
    => Promise<{ ok: boolean; replyText: string; advisoryText?: string }>;
  /**
   * ガード所見の投稿枠をこのスレッド用に確保する (true = 確保成功)。
   * 未配線なら毎回投稿 (従来どおり)。 spawn 再入 (質問回答) のたびに同じ注記を
   * 繰り返さず、並行した再入でも二重投稿しないための claim。
   */
  guardAdvisoryPostClaims?: GuardAdvisoryPostClaims;
  /**
   * spawn に必要な情報 (関係プロジェクト / タスク内容) が投稿から取れないとき、
   * スレッド内で聞き返す (forum-spawn-intake.ts)。 質問を出せたら true。
   * 未配線なら従来どおり平文で不足を伝えて終わる。
   */
  requestIntake?: (input: {
    thread: ForumSpawnThread;
    requesterUserId: string;
    title: string;
    body: string;
    missing: readonly ForumSpawnMissingField[];
    /** missing に consultation を含むときの質問文。 */
    consultationQuestion?: string;
    /** missing に site を含むときの候補 (担当拠点)。 */
    siteChoices?: readonly ForumSpawnSiteChoice[];
  }) => Promise<boolean>;
  /**
   * 本社の Session forum のみ: 関係プロジェクトの担当拠点で起動する (2026-10-07 neco 指示)。
   * 担当が 1 拠点ならその拠点の Cc へ渡し、 複数なら起動先を聞き返す。 未配線は本社で起動する。
   */
  spawnSites?: Pick<SpawnSitePort, "forProject" | "route">;
  hasExistingRun: (triggeredBy: string) => boolean;
  /**
   * 本社のみ: 拠点タグ付きの新規投稿を、その拠点での起動指示として連合リンクへ渡す
   * (spec/feature/federation-link.md §本社からのセッション起動)。 渡せたら拠点名、
   * 拠点指定が無ければ null (本社で起動する)。
   */
  routeRemoteSpawn?: (input: {
    guildId: string;
    channelId: string;
    authorId: string | null;
    title: string;
    body: string;
    runtimeRules: readonly string[];
    appliedTagNames: readonly string[];
    project?: string | null;
    /** true なら起動先を確かめるだけ (記録も送信もしない)。 */
    preview?: boolean;
  }) => { siteName: string; denied?: SiteActorDenial } | null;
  /**
   * 起動モデル確定時にスレッド名へモデル絵文字を付けるための rename 口 (best-effort)。
   * 未配線ならリネームしない。 2026-09-02 neco 指示。
   */
  renameThread?: (threadId: string, name: string) => Promise<void>;
  /** Cc の Forum 返信も必ず親 Forum webhook + thread_id で投稿する。 */
  postToThread: (threadId: string, content: string) => Promise<void>;
  /** Discord の ThreadCreate と starter message 作成競合を bounded retry するための差し替え口。 */
  wait?: (ms: number) => Promise<void>;
  log: { info: (message: string) => void; warn: (message: string) => void };
}

const activeForumSpawnThreads = new Map<string, Promise<unknown>>();

/** 本社の持ち主でない人の本社での起動を、 持ち主への依頼として断る。 */
async function forwardNonOwnerLaunch(deps: ForumSpawnDeps, thread: ForumSpawnThread, requesterId: string): Promise<void> {
  deps.log.warn(`forum-spawn non-owner launch forwarded as request author=${requesterId} thread=${thread.id}`);
  const delivered = await (deps.notifyOwnerRequest?.({
    platform: "discord",
    requesterId,
    action: "Session フォーラムでの起動",
    whereId: thread.id,
    detail: thread.name,
  }) ?? Promise.resolve(false)).catch(() => false);
  await reply(deps, thread, ownerRequestReply(delivered));
}

export async function handleForumSpawnThread(
  deps: ForumSpawnDeps,
  thread: ForumSpawnThread,
  options: { allowSiteRoute?: boolean } = {},
): Promise<void> {
  if (thread.parentId !== deps.sessionForumId) return;
  if (hasConcordiaManagedForumTag(thread)) {
    deps.log.info(`forum-spawn Cc-managed thread ignored thread=${thread.id}`);
    return;
  }
  if (!thread.ownerId || thread.ownerId === deps.botUserId) return;
  const hqAllowed = deps.isLaunchUserAllowed?.(thread.ownerId) === true;
  // 本社の持ち主でなくても、 拠点行きの投稿 (拠点タグ・依頼文の名指し) は拠点の持ち主かどうかで決める (案 A)。
  // 拠点へ渡す口が無い Bot (子会社など) では従来どおり持ち主への依頼として断る。
  if (!hqAllowed && !deps.routeRemoteSpawn) {
    await forwardNonOwnerLaunch(deps, thread, thread.ownerId);
    return;
  }
  const launch: ForumSpawnLaunch = { hqAllowed, allowSiteRoute: options.allowSiteRoute ?? true };
  const previous = activeForumSpawnThreads.get(thread.id) ?? Promise.resolve();
  // 前イベントの失敗は元の呼び出し側が報告する。次のタグ決定イベントは失わない。
  const current = previous.catch(() => undefined).then(() => executeForumSpawn(deps, thread, undefined, launch));
  activeForumSpawnThreads.set(thread.id, current);
  try { await current; }
  finally { if (activeForumSpawnThreads.get(thread.id) === current) activeForumSpawnThreads.delete(thread.id); }
}

/**
 * spawn 続行部。 再入口は不足情報の回答 (forum-spawn-intake.ts): 補完した本文と
 * 選択回答の override を渡し、タグ状態は取り直す。 重複 run 判定 (triggered_by) が
 * 冪等性を守る。 起動の役職承認は廃止済み (staff-roster.md §3)。
 */
export async function executeForumSpawn(
  deps: ForumSpawnDeps,
  thread: ForumSpawnThread,
  suppliedContent?: SuppliedForumSpawnContent,
  launch: ForumSpawnLaunch = {},
): Promise<ForumSpawnResult> {
  const hqAllowed = launch.hqAllowed ?? true;
  const allowSiteRoute = launch.allowSiteRoute ?? true;
  // 拠点へ渡すときの操作者: 聞き返しに答えた人、 それ以外は投稿した人。
  const actorUserId = suppliedContent?.actorUserId ?? thread.ownerId;
  const triggeredBy = buildForumSpawnTrigger(thread.guildId, thread.id);
  if (deps.hasExistingRun(triggeredBy)) {
    deps.log.info(`forum-spawn duplicate ignored thread=${thread.id}`);
    return { ok: true };
  }
  if (deps.department?.archived) {
    await reply(deps, thread, `部署「${deps.department.name}」は廃止されているため、セッションを起動しません。`);
    return { ok: false, error: "department archived" };
  }

  // Di のタイプ選択と企画議論は Cc の起動情報聞き返しより先に判定する。
  let initialTags: ForumTagState;
  try { initialTags = await thread.fetchTagState(); }
  catch (error) {
    deps.log.warn(`forum-spawn initial tag refresh failed thread=${thread.id}: ${String(error)}`);
    return { ok: false, error: "forum tag refresh failed" };
  }
  const discussionPolicy = forumDiscussionSpawnPolicy(initialTags);
  if (discussionPolicy === "pending" || discussionPolicy === "planning") {
    deps.log.info(`forum-spawn deferred to Di thread=${thread.id} policy=${discussionPolicy}`);
    return { ok: false, error: discussionPolicy === "pending" ? "discussion type pending" : "Di planning discussion" };
  }

  let title = suppliedContent?.title;
  let body = suppliedContent?.body;
  if (title === undefined || body === undefined) {
    const starter = await fetchStarterWithRetry(thread, deps.wait);
    if (!starter) {
      await reply(deps, thread, "最初の投稿を取得できなかったため、セッションを起動できませんでした。");
      return { ok: false, error: "starter message unavailable" };
    }
    title = thread.name;
    body = starter.content.trim();
    if (isConcordiaSessionStarter(body)) {
      deps.log.info(`forum-spawn webhook-created Session thread ignored thread=${thread.id}`);
      return { ok: false, error: "Concordia-managed starter" };
    }
  }
  if (deps.routeRemoteSpawn) {
    // 拠点タグ付きの投稿は本社では起動せず、拠点の Cc に起動させる。 投稿・返信は本社が代行する。
    const tagNames = appliedTagNames(thread);
    const remote = deps.routeRemoteSpawn({
      guildId: thread.guildId,
      channelId: thread.id,
      authorId: actorUserId,
      title,
      body,
      runtimeRules: activeRuntimeRuleNames(thread),
      appliedTagNames: tagNames,
      // 拠点は依頼文から project を引けないので、本社で解決できた分だけ渡す (取れなければ拠点の workspace root)。
      project: suppliedContent?.project?.trim() || deps.resolveProjectTarget(title, body)?.project || null,
      ...(allowSiteRoute ? {} : { preview: true }),
    });
    if (remote && !allowSiteRoute) {
      // タグの付け替えでは拠点へ起動を渡さない (誰が付け替えたかを確かめられないため)。
      deps.log.warn(`forum-spawn site route skipped on tag update thread=${thread.id} site=${remote.siteName}`);
      await reply(deps, thread, `タグの変更では拠点「${remote.siteName}」へ起動を渡しません。拠点で起動するときは新しい投稿で依頼してください。`);
      return { ok: false, error: "site route skipped on tag update" };
    }
    if (remote?.denied) {
      // 拠点の持ち主ではない人の起動は拠点へ渡さず、 本社でも起動しない (SPEC-FED-OWNER-CHECK)。
      deps.log.warn(`forum-spawn site route denied thread=${thread.id} site=${remote.siteName} reason=${remote.denied}`);
      await reply(deps, thread, hqSiteRouteDenialMessage(remote.denied, remote.siteName, "セッションの起動"));
      return { ok: false, error: `site route denied: ${remote.denied}` };
    }
    if (remote) {
      deps.log.info(`forum-spawn routed to site thread=${thread.id} site=${remote.siteName}`);
      await markThreadForSite(deps, thread, remote.siteName);
      await reply(deps, thread, `拠点「${remote.siteName}」の Cc にセッションの起動を依頼しました。起動結果はこのスレッドに届きます。`);
      return { ok: true };
    }
  }
  if (!hqAllowed) {
    // 拠点行きでない投稿を、 本社の持ち主でない人の依頼で本社で起動しない。
    await forwardNonOwnerLaunch(deps, thread, actorUserId ?? "");
    return { ok: false, error: "owner only" };
  }
  if (deps.guardInstruction) {
    // 子会社: 依頼本文をガード (ロック/予算/Sonnet 判定 + 監査記録) に通してから進む。
    const guarded = await deps.guardInstruction({
      userId: thread.ownerId ?? "",
      userLabel: thread.ownerId ? `<@${thread.ownerId}>` : "unknown",
      instruction: `${title}\n\n${body}`,
    });
    if (!guarded.ok) {
      deps.log.warn(`forum-spawn guarded deny thread=${thread.id} owner=${thread.ownerId ?? "-"}`);
      await reply(deps, thread, guarded.replyText);
      return { ok: false, error: "subsidiary guard denied the request" };
    }
    if (guarded.advisoryText && (deps.guardAdvisoryPostClaims?.claim(thread.id) ?? true)) {
      // ガード所見は advisory: スレッドへ注記して起動は続ける。注記の投稿失敗で
      // spawn を止めない (所見は監査記録にも残っている)。 質問への回答などで
      // ガードが再実行されても、同じスレッドへの注記は 1 回だけ (2026-09-02 neco 指示)。
      try {
        await reply(deps, thread, guarded.advisoryText);
      } catch (error) {
        deps.guardAdvisoryPostClaims?.release(thread.id);
        deps.log.warn(`forum-spawn advisory note post failed thread=${thread.id}: ${(error as Error).message}`);
      }
    }
  }
  // project の解決順:
  //  1. 質問への選択メニュー回答 (override) — registry 再解決に賭けない。子会社の関係
  //     プロジェクトは project code registry に載っていないことがあり、回答を本文追記
  //     だけで再解決すると毎回失敗して質問がループする。
  //  2. project code registry (本文/タイトルから)。
  //  3. 子会社のみ: 関係プロジェクト名そのものを本文/タイトルから照合する。
  //  4. 部署フォーラムのみ: 部署の担当プロジェクト名を本文/タイトルから照合する。
  const departmentProjects = deps.department?.projects ?? [];
  // 部署フォーラムで担当プロジェクトが無い部署 (技術相談など) はプロジェクトを要らない。
  // ただし子会社は関係プロジェクトで起動範囲を閉じる (subsidiary-delegation §3.4) ため、
  // 部署であってもプロジェクトを必須にする (本社の作業領域全体を子会社の依頼で読ませない)。
  // 例外は読み取り専用の相談部署 (tech-consultation.md §6): プロジェクトを拾わず、 Cc が空の
  // 相談用ディレクトリとツール制限で閉じ込めて起動する。
  // 本社の窓口と担当プロジェクトの無い部署では関係プロジェクトは任意。 投稿から取れなければ
  // 「無い」としてプロジェクト無しで起動し、聞き返さない (2026-10-07 neco 指示: 無いなら無いで
  // 良い。取れない回答を聞き返し続けて同じ質問が 3 回出た)。 子会社と担当プロジェクトのある部署は
  // 起動範囲を閉じる制約なので必須のまま。
  const inSubsidiary = deps.subsidiaryId !== null && deps.subsidiaryId !== undefined;
  const projectlessConsult = inSubsidiary && deps.department?.projectless === true;
  const projectRequired = !projectlessConsult && (inSubsidiary || departmentProjects.length > 0);
  const project = projectlessConsult ? null
    : (suppliedContent?.project ? asSubsidiaryProjectTarget(suppliedContent.project) : null)
      ?? deps.resolveProjectTarget(title, body)
      ?? matchSubsidiaryProjectInText(title, body, deps.resolveSubsidiaryProjects?.() ?? [])
      ?? matchSubsidiaryProjectInText(title, body, departmentProjects);
  // Session forum への投稿は「起動依頼」。 起動に要る情報が欠けていたら平文の拒否で
  // 終わらせず、 同じスレッドで聞き返す (2026-09-01 neco 指示 3)。
  const missing = detectMissingForumSpawnInfo({ body, projectResolved: project !== null || !projectRequired });
  if (missing.length > 0 || (!project && projectRequired)) {
    await askForMissingForumSpawnInfo(deps, thread, { title, body, missing });
    return { ok: false, error: "missing information requested" };
  }
  const isSubsidiary = deps.subsidiaryId !== null && deps.subsidiaryId !== undefined;
  if (isSubsidiary && !deps.resolveSubsidiaryProjects) {
    // 子会社 id だけ配線されて scope resolver が欠けた構成を、本社相当の無制限として扱わない。
    deps.log.warn(`forum-spawn subsidiary project scope unavailable thread=${thread.id}`);
    await reply(deps, thread, "この窓口の担当プロジェクト設定を確認できないため起動しません。");
    return { ok: false, error: "subsidiary project scope unavailable" };
  }
  if (project && deps.department && departmentProjects.length > 0
    && !isProjectNameInScope(project.project, departmentProjects)) {
    deps.log.warn(`forum-spawn project out of department scope thread=${thread.id} department=${deps.department.id}`);
    await reply(deps, thread, `部署「${deps.department.name}」の担当範囲外のため起動しません。`);
    return { ok: false, error: "project out of department scope" };
  }
  if (project && deps.resolveSubsidiaryProjects) {
    // 子会社は担当プロジェクト以外のスレッドから起動しない。 未設定 (空集合) も起動しない
    // — 「設定していない窓口は何でも起こせる」 を作らないため (spec §3.4)。
    const projects = deps.resolveSubsidiaryProjects();
    if (!isProjectNameInScope(project.project, projects)) {
      // project 設定は管理 API 入力なので、診断ログは JSON 化して改行によるログ偽装を防ぐ。
      deps.log.warn(
        `forum-spawn project out of subsidiary scope thread=${thread.id} `
        + `project=${JSON.stringify(project.project)} scope=${JSON.stringify(projects)}`,
      );
      await reply(
        deps,
        thread,
        "この窓口の担当範囲外のため起動しません。",
      );
      return { ok: false, error: "project out of subsidiary scope" };
    }
  }
  // 関係プロジェクトの担当拠点で起動する (federation-link.md SPEC-FED-SPAWN-SITE)。 部署フォーラムは
  // 部署の起動既定を拠点へ渡せないので対象外。
  if (project && deps.spawnSites && !deps.department && !inSubsidiary) {
    const routed = await routeForumSpawnToProjectSite(deps, deps.spawnSites, thread, {
      title, body, project: project.project, supplied: suppliedContent?.site, actorUserId, allowSiteRoute,
    });
    if (routed) return routed;
  }
  // 技術相談の事前ヒアリング (tech-consultation.md §3)。 回答の前提が揃うまで起動しない。
  // 起動の直前ではなく、ここで揃うまで聞き返す。
  let consultationIntake: ConsultIntake | null = null;
  if (deps.department?.intake) {
    // 役職は投稿者の Discord ロールが先 (§3.1)。 読めなくても起動は止めず、 聞き返しに回す。
    const roleFromDiscord = thread.ownerId && deps.consultRoleFromDiscord
      ? await deps.consultRoleFromDiscord(thread.guildId, thread.ownerId).catch((error: unknown) => {
        deps.log.warn(`forum-spawn consult role lookup failed thread=${thread.id}: ${(error as Error).message}`);
        return null;
      })
      : null;
    const resolved = resolveConsultIntake({
      title,
      body,
      defaults: thread.ownerId ? deps.consultIntakeDefaults?.(thread.ownerId) ?? null : null,
      roleFromDiscord,
    });
    if (resolved.missing.length > 0) {
      await askForMissingForumSpawnInfo(deps, thread, {
        title,
        body,
        missing: ["consultation"],
        consultationQuestion: buildConsultIntakeQuestion(resolved),
      });
      return { ok: false, error: "consultation intake requested" };
    }
    consultationIntake = resolved.intake;
  }
  const templates = await deps.templates();
  const modelChoices = forumModelChoices(templates);
  let template: DelegationTemplateLite | null = null;
  let modelTarget: { nick: ForumModelNick; provider: string; model: string; effort: ForumEffort; emoji: string | null } | null = null;
  // 部署の起動既定値 (テンプレート / provider) で起動する。 Cc 側 (admin spawn) が既定値を当てる。
  let useDepartmentLaunch = false;
  if (suppliedContent?.model) {
    // モデル/Effort 質問カードの回答が正 (2026-09-02 neco 指示: Test forum と同型の選択)。
    const choice = modelChoices.find((candidate) => candidate.nick === suppliedContent.model);
    if (!choice) {
      // suppliedContent は interaction 境界から来る。未検証値をログ行や Discord の
      // Markdown へ直接反射せず、診断ログでは JSON 文字列化して改行を無害化する。
      deps.log.warn(
        `forum-spawn supplied model unavailable thread=${thread.id} `
        + `model=${JSON.stringify(suppliedContent.model)}`,
      );
      await reply(deps, thread, "選択されたモデルは利用できません。もう一度選択してください。");
      return { ok: false, error: "supplied model unavailable" };
    }
    modelTarget = {
      nick: choice.nick,
      provider: choice.provider,
      model: choice.model,
      effort: normalizeForumEffort(choice.provider, suppliedContent.effort),
      emoji: choice.emoji,
    };
  } else if (suppliedContent?.template) {
    // 旧テンプレ選択カードの回答互換。
    // 旧 call_name (opus-5-5 等) の回答は改名後のテンプレートへ解決する。
    const suppliedName = canonicalTemplateCallName(suppliedContent.template);
    const chosen = templates.find(
      (candidate) => candidate.call_name === suppliedName
        && candidate.is_active && candidate.forum_tag === true,
    );
    if (!chosen) {
      deps.log.warn(
        `forum-spawn supplied template unavailable thread=${thread.id} `
        + `template=${JSON.stringify(suppliedContent.template)}`,
      );
      await reply(deps, thread, "選択された起動テンプレは利用できません。もう一度選択してください。");
      return { ok: false, error: "supplied template unavailable" };
    }
    template = chosen;
  } else {
    // モデルは投稿に明示があるときだけ自動確定し、無ければ質問で人間に選んでもらう
    // (2026-09-02 neco 指示: モデルも明示的でなければ聞く)。
    // selector (Sonnet の推測) は質問面が未配線な構成のフォールバックに残す。
    const explicitModel = matchExplicitForumModel(title, body, modelChoices);
    const explicitTemplate = explicitModel ? null : matchExplicitForumTemplate(title, body, templates);
    if (explicitModel) {
      modelTarget = {
        nick: explicitModel.choice.nick,
        provider: explicitModel.choice.provider,
        model: explicitModel.choice.model,
        effort: normalizeForumEffort(explicitModel.choice.provider, explicitModel.effort),
        emoji: explicitModel.choice.emoji,
      };
    } else if (explicitTemplate) {
      template = explicitTemplate;
    } else if (deps.department?.hasLaunchDefault) {
      // 部署が起動の既定を持つなら聞き返さない (departments.md §9.3)。
      useDepartmentLaunch = true;
    } else if (deps.requestIntake) {
      deps.log.info(`forum-spawn model not explicit; asking thread=${thread.id}`);
      await askForMissingForumSpawnInfo(deps, thread, { title, body, missing: ["template"] });
      return { ok: false, error: "template selection requested" };
    } else {
      const selection = await deps.selectTemplate({ title, body, templates });
      if (!selection.ok) {
        deps.log.info(`forum-spawn template selection needs input thread=${thread.id}: ${selection.error}`);
        await askForMissingForumSpawnInfo(deps, thread, { title, body, missing: ["template"] });
        return { ok: false, error: "template selection requested" };
      }
      template = selection.template;
    }
  }
  const provider = modelTarget?.provider ?? template?.target_provider
    ?? (useDepartmentLaunch ? "部署の既定" : null);
  if (!provider) {
    deps.log.warn(`forum-spawn selected template missing provider thread=${thread.id} template=${template?.call_name ?? "-"}`);
    await reply(deps, thread, `起動テンプレ \`${template?.call_name ?? "?"}\` の provider 設定がありません。`);
    return { ok: false, error: "selected template has no provider" };
  }

  let freshTagState = suppliedContent?.tagState;
  if (!freshTagState) {
    try {
      freshTagState = await thread.fetchTagState();
    } catch (error) {
      deps.log.warn(`forum-spawn tag refresh failed thread=${thread.id}: ${(error as Error).message}`);
      await reply(deps, thread, "Forum タグの最新状態を確認できなかったため、セッションを起動しませんでした。");
      return { ok: false, error: "forum tag refresh failed" };
    }
  }
  if (hasConcordiaManagedForumTag(freshTagState)) {
    deps.log.info(`forum-spawn explicit/Cc-managed thread ignored after refresh thread=${thread.id}`);
    return { ok: false, error: "Concordia-managed forum tag" };
  }
  const activeRuntimeRules = activeRuntimeRuleNames(freshTagState);


  // delegation invoke (「実装タスク」ラッパー + 完了駆動 run) ではなく /spawn と同じ
  // 素のセッション起動 + startup inject を使う (2026-09-02 neco 指示: Inject は spawn の
  // ものと同一に)。 delegation 経由だと一問一答で即 session-end してしまい、 Forum
  // スレッドを窓口にした対話セッションにならない。
  const prompt = buildForumSpawnPrompt(title, body, activeRuntimeRules);
  // 表示名は依頼者メモの見出しに使うだけ。 取れなくても起動は止めない。
  const requesterDisplayName = thread.ownerId && deps.resolveUserDisplayName
    ? await deps.resolveUserDisplayName(thread.guildId, thread.ownerId).catch(() => null)
    : null;
  const commonSpawnFields = {
    prompt,
    ...(project ? { project: project.project } : {}),
    subsidiary_id: deps.subsidiaryId ?? null,
    ...(deps.department ? { department: deps.department.id } : {}),
    ...(requesterDisplayName ? { requester_display_name: requesterDisplayName } : {}),
    ...(consultationIntake ? { consultation_intake: { ...consultationIntake, source: "forum" } } : {}),
    requester_discord_user_id: thread.ownerId,
    source_discord_guild_id: thread.guildId,
    source_discord_channel_id: thread.id,
    // 受付が確かめた依頼者 (スレッドの作成者) を控えで渡す (相談 API の起動は控えの中身だけを使う)。
    ...consultIntakeVoucherField({
      requesterId: thread.ownerId, subsidiaryId: deps.subsidiaryId ?? null, guildId: thread.guildId, channelId: thread.id,
    }),
  };
  // モデル別絵文字 (🦸 fable / 🧙‍♂️ opus / ☀️ sol …) を優先し、選択元に
  // 無ければ同じモデルの別テンプレ、最後に起動テンプレ自身から補完する。
  // spawn metadata と Forum 表示で同じ値を使い、状態リネーム時の不一致を防ぐ。
  const spawnModel = modelTarget?.model ?? template?.model ?? null;
  const spawnEmoji = modelTarget?.emoji
    ?? modelEmojiFromTemplates(spawnModel, templates)
    ?? template?.emoji?.trim()
    ?? "";
  const result = await callConcordia<{
    ok: boolean;
    pid?: number | null;
  }>(deps.concordiaUrl, "POST", "/v1/admin/spawn-session", modelTarget
    ? {
      // モデル直指定は /spawn の provider 経路と同じ (effort の options 形も同一)。
      provider: modelTarget.provider,
      model: modelTarget.model,
      options: modelTarget.provider === "claude"
        ? { effort: modelTarget.effort }
        : { model_reasoning_effort: modelTarget.effort },
      // モデル絵文字を session の delegation_emoji にする。 これが無いと session channel /
      // スレッドの状態リネームで絵文字が落ちる (2026-09-03 neco 指示)。
      ...(spawnEmoji ? { emoji: spawnEmoji } : {}),
      ...commonSpawnFields,
    }
    : template
      ? {
        template: template.call_name,
        inject_prompt: false,
        ...commonSpawnFields,
      }
      // 部署の起動既定値で起動する (provider / template は Cc 側が部署から当てる)。
      : commonSpawnFields);
  const spawnLabel = modelTarget ? modelTarget.model : template ? template.call_name : `department:${deps.department?.id ?? "-"}`;
  if ("error" in result || !result.ok) {
    const error = "error" in result ? result.error : "session spawn failed";
    // API / SDK のエラーには local path、private endpoint、command line が含まれ得る。
    // 詳細は改行を無害化した内部ログに限定し、外部 guild へは安定した文面だけを返す。
    deps.log.warn(
      `forum-spawn failed thread=${thread.id} target=${spawnLabel}: ${JSON.stringify(error)}`,
    );
    // 月次予算を使い切っていたら、 その理由だけは本人に返す (数値は出さず WebUI へ案内する、 usage-budgets.md §5)。
    // 会社のセッション上限に達していたときも同じく理由を返す (usage-budgets.md §9)。
    const budgetRefusal = budgetRefusalText(String(error));
    const capRefusal = budgetRefusal ? null : sessionCapRefusalText(String(error));
    await reply(deps, thread, budgetRefusal ?? capRefusal ?? "セッション起動に失敗しました。Bot のログを確認してください。");
    return {
      ok: false,
      error: budgetRefusal ? "budget exhausted" : capRefusal ? "session cap reached" : "session spawn failed",
    };
  }
  deps.log.info(
    `forum-spawn requested thread=${thread.id} target=${spawnLabel} ` +
    `provider=${provider} project=${project?.project ?? "-"} pid=${result.pid ?? "n/a"}` +
    (modelTarget ? ` effort=${modelTarget.effort}` : ""),
  );
  // 相談 (事前ヒアリングのある部署) のスレッドはタイトルを変えない (2026-10-06 neco 指示)。
  if (spawnEmoji && deps.renameThread && !deps.department?.intake && !thread.name.startsWith(spawnEmoji)) {
    // 起動モデルが決まったらスレッド名にモデル絵文字を前置する (2026-09-02 neco 指示)。
    // リネーム失敗 (権限/レート制限) で起動フローは止めない。
    const renamed = `${spawnEmoji} ${thread.name}`.slice(0, 100);
    try {
      await deps.renameThread(thread.id, renamed);
    } catch (error) {
      deps.log.warn(`forum-spawn thread rename failed thread=${thread.id}: ${(error as Error).message}`);
    }
  }
  // スレッド名は変わり、本文は会話に流れるので、起動時に依頼内容を投稿し直す (2026-10-13 依頼)。
  // 投稿に失敗しても起動は成立しているので、起動の通知は続ける。
  await deps.postToThread(thread.id, formatForumRequestRecap({ title, body })).catch((error: unknown) =>
    deps.log.warn(`forum-spawn request recap failed thread=${thread.id}: ${(error as Error).message}`));
  await reply(
    deps,
    thread,
    `${spawnEmoji ? `${spawnEmoji} ` : ""}Cc が${deps.department ? `部署「${deps.department.name}」の` : ""}セッションを起動しました（provider: \`${provider}\``
    + `${spawnModel ? `, model: \`${spawnModel}\`` : ""}`
    + `${modelTarget ? `, effort: \`${modelTarget.effort}\`` : ""}）。このスレッドがセッションとの窓口になります。`,
  );
  return { ok: true };
}

/**
 * 不足情報をスレッドで質問する。 質問面が未配線 / 依頼者不明 / 聞き返し上限のときは
 * 何が足りないかを平文で伝えて終わる (無言で捨てない)。
 */
/**
 * 担当拠点の判定。 拠点へ渡した・起動先を聞き返したら結果を返し、 本社で起動するなら null。
 * 選んだ値 (supplied) が本社なら null、 拠点ならその拠点へ渡す。
 */
async function routeForumSpawnToProjectSite(
  deps: ForumSpawnDeps,
  sites: Pick<SpawnSitePort, "forProject" | "route">,
  thread: ForumSpawnThread,
  input: { title: string; body: string; project: string; supplied?: string; actorUserId: string | null; allowSiteRoute: boolean },
): Promise<ForumSpawnResult | null> {
  if (input.supplied === FORUM_SPAWN_HQ_SITE) return null;
  const candidates = input.supplied ? [] : sites.forProject(input.project);
  const siteId = input.supplied ?? (candidates.length === 1 ? candidates[0]!.siteId : null);
  if (!input.allowSiteRoute && (siteId || candidates.length > 0)) {
    // タグの付け替えでの再開は拠点へ渡さない。 担当拠点のある作業を本社で黙って起動もしない。
    await reply(deps, thread, "タグの変更では担当拠点へ起動を渡しません。新しい投稿で依頼してください。");
    return { ok: false, error: "site route skipped on tag update" };
  }
  if (!siteId) {
    if (candidates.length === 0) return null;
    await askForMissingForumSpawnInfo(deps, thread, { title: input.title, body: input.body, missing: ["site"], siteChoices: candidates });
    return { ok: false, error: "site selection requested" };
  }
  const routed = sites.route({
    site: siteId, guildId: thread.guildId, channelId: thread.id, authorId: input.actorUserId,
    title: input.title, body: input.body, options: { project: input.project },
    runtimeRules: activeRuntimeRuleNames(thread),
  });
  if (!routed.ok) {
    // 担当拠点へ渡せないときに本社で黙って起動しない (拠点のマシンでしか動かない前提の作業がある)。
    deps.log.warn(`forum-spawn project site route failed thread=${thread.id} site=${siteId} reason=${routed.reason}`);
    await reply(deps, thread, `担当拠点へ起動を渡せませんでした: ${siteSpawnFailureMessage(routed.reason)}`);
    return { ok: false, error: `site route failed: ${routed.reason}` };
  }
  deps.log.info(`forum-spawn routed to project site thread=${thread.id} site=${routed.siteId} project=${JSON.stringify(input.project)}`);
  await markThreadForSite(deps, thread, routed.siteName);
  // 起動先を答えた人の拠点で起動する (拠点へ渡るのは答えた人がその拠点の持ち主のときだけ)。 誰の拠点かをはっきり返す。
  const message = input.supplied
    ? `あなたの拠点「${routed.siteName}」で起動します (関係プロジェクト \`${input.project}\`)。起動結果はこのスレッドに届きます。`
    : `関係プロジェクト \`${input.project}\` の担当拠点「${routed.siteName}」の Cc にセッションの起動を依頼しました。起動結果はこのスレッドに届きます。`;
  await reply(deps, thread, message);
  return { ok: true };
}

/**
 * 拠点へ渡したスレッドのタイトルに拠点の印 (`[M]` など) を付ける (2026-10-10 neco 指示)。
 * 改名の失敗で起動の依頼は取り消さない (依頼は送信済み)。
 */
async function markThreadForSite(deps: ForumSpawnDeps, thread: ForumSpawnThread, siteName: string): Promise<void> {
  if (!thread.rename) return;
  const name = markSiteTitle(thread.name, siteName);
  if (name === thread.name) return;
  try {
    await thread.rename(name);
  } catch (error) {
    deps.log.warn(`forum-spawn site title mark failed thread=${thread.id}: ${(error as Error).message}`);
  }
}

async function askForMissingForumSpawnInfo(
  deps: ForumSpawnDeps,
  thread: ForumSpawnThread,
  content: {
    title: string; body: string; missing: readonly ForumSpawnMissingField[]; consultationQuestion?: string;
    siteChoices?: readonly ForumSpawnSiteChoice[];
  },
): Promise<void> {
  const missing = content.missing.length > 0 ? content.missing : (["project"] as const);
  deps.log.info(`forum-spawn info missing thread=${thread.id} fields=${missing.join(",")}`);
  if (deps.requestIntake && thread.ownerId) {
    try {
      const asked = await deps.requestIntake({
        thread,
        requesterUserId: thread.ownerId,
        title: content.title,
        body: content.body,
        missing,
        ...(content.consultationQuestion ? { consultationQuestion: content.consultationQuestion } : {}),
        ...(content.siteChoices ? { siteChoices: content.siteChoices } : {}),
      });
      if (asked) return;
    } catch (error) {
      deps.log.warn(`forum-spawn intake question failed thread=${thread.id}: ${(error as Error).message}`);
      // カード投稿の失敗を無言で終わらせず、webhook の通常返信経路を試す。
    }
  }
  await reply(deps, thread, forumSpawnIntakeGiveUpMessage(missing));
}

/** 明示照合の対象から外す一般語 (本文に頻出し、テンプレ指定の意図と読めない)。 */
const EXPLICIT_TEMPLATE_STOPWORDS = new Set(["claude", "code", "forum", "gpt", "session"]);

/**
 * モデル別の絵文字を Delegation template 群から引く (2026-09-02 neco 指示:
 * Fable=🦸 / Opus=🧙‍♂️ / Sol=☀️ など)。 モデル id のトークン (fable / opus / sol /
 * sonnet / haiku / luna / terra …) で call_name が始まる素のモデルテンプレ
 * (fable-mid / opus-mid / sol-mid / haiku 等) の emoji を採用する。
 * 優先順: call_name がトークン一致 > `<token>-mid` > その他の先頭一致 (名前順)。
 * 引けなければ null (呼び出し側はテンプレ自身の emoji へフォールバック)。
 */
export function modelEmojiFromTemplates(
  model: string | null | undefined,
  templates: readonly DelegationTemplateLite[],
): string | null {
  const normalized = model?.trim().toLowerCase();
  if (!normalized) return null;
  const tokens = normalized.split(/[^a-z0-9.]+/).filter(
    (token) => token.length >= 3 && !/^\d/.test(token) && !EXPLICIT_TEMPLATE_STOPWORDS.has(token),
  );
  const candidates = templates
    .filter((candidate) => candidate.is_active && candidate.emoji?.trim())
    .flatMap((candidate) => {
      const name = candidate.call_name.toLowerCase();
      const token = tokens.find((t) => name === t || name.startsWith(`${t}-`));
      if (!token) return [];
      const rank = name === token ? 0 : name === `${token}-mid` ? 1 : 2;
      return [{ rank, name, emoji: candidate.emoji.trim() }];
    })
    .sort((a, b) => a.rank - b.rank || a.name.localeCompare(b.name));
  return candidates[0]?.emoji ?? null;
}

/**
 * 投稿タイトル/本文がテンプレ (モデル) を明示しているときだけ、そのテンプレを返す。
 * 照合キーは call_name・model 全文・model のトークン (例: claude-sonnet-5 → sonnet)。
 * 0 件 = 明示なし、2 件以上 = 曖昧 — どちらも null (質問で人間に選んでもらう)。
 */
export function matchExplicitForumTemplate(
  title: string,
  body: string,
  templates: readonly DelegationTemplateLite[],
): DelegationTemplateLite | null {
  const haystack = `${title}\n${body}`.toLowerCase();
  const haystackTokens = new Set(haystack.split(/[^a-z0-9.]+/).filter(Boolean));
  const matched = templates.filter((candidate) => {
    if (!candidate.is_active || candidate.forum_tag !== true) return false;
    const identifiers = new Set([candidate.call_name.toLowerCase()]);
    const modelTokens = new Set<string>();
    const model = candidate.model?.trim().toLowerCase();
    if (model) {
      identifiers.add(model);
      for (const token of model.split(/[^a-z0-9.]+/)) {
        if (token.length >= 3 && !/^\d/.test(token) && !EXPLICIT_TEMPLATE_STOPWORDS.has(token)) {
          modelTokens.add(token);
        }
      }
    }
    const hasIdentifier = [...identifiers]
      .some((identifier) => identifier.length >= 3 && includesIdentifier(haystack, identifier));
    const hasModelToken = [...modelTokens].some((token) => haystackTokens.has(token));
    return hasIdentifier || hasModelToken;
  });
  return matched.length === 1 ? matched[0] ?? null : null;
}

function includesIdentifier(haystack: string, identifier: string): boolean {
  let index = haystack.indexOf(identifier);
  while (index >= 0) {
    const before = haystack[index - 1];
    const after = haystack[index + identifier.length];
    if ((!before || !/[a-z0-9._-]/.test(before)) && (!after || !/[a-z0-9._-]/.test(after))) {
      return true;
    }
    index = haystack.indexOf(identifier, index + 1);
  }
  return false;
}

export function isConcordiaSessionStarter(content: string): boolean {
  return /^\*\*(?:Session|TaskWorkflow)\*\* `[^`]+`/m.test(content)
    && /\*\*(?:Repo|Repository)\*\*/.test(content);
}

export function buildForumSpawnTrigger(guildId: string, threadId: string): string {
  return `${FORUM_SPAWN_TRIGGER_PREFIX}:${guildId}:${threadId}`;
}

export function parseForumSpawnTrigger(value: string | null | undefined): { guildId: string; threadId: string } | null {
  if (!value) return null;
  const [prefix, guildId, threadId, ...rest] = value.split(":");
  if (prefix !== FORUM_SPAWN_TRIGGER_PREFIX || !guildId || !threadId || rest.length > 0) return null;
  return { guildId, threadId };
}

export function buildForumSpawnPrompt(
  title: string,
  body: string,
  activeRuntimeRules: readonly string[] = [],
): string {
  return [
    "## Discord Session forum request",
    "以下はフォーラム投稿者からの作業依頼の正本です。この内容を今回のタスクとして着手し、",
    "最初に質問せず、意図を推定して実装・作業まで進めてください。進捗と結果は投稿元スレッドへ報告されます。",
    "",
    `Title: ${title.trim()}`,
    ...(activeRuntimeRules.length > 0
      ? ["", `Active rules: ${activeRuntimeRules.join(", ")}`]
      : []),
    "",
    body.trim() || "（本文なし）",
  ].join("\n");
}

/**
 * 子会社の関係プロジェクト名を project target の形にする。 spawn は project 名だけを
 * `/v1/admin/spawn-session` へ渡し、 cwd は workspace roots からサーバ側が解決するため
 * code / cwd はここでは持たない。
 */
function asSubsidiaryProjectTarget(name: string): ForumProjectTarget | null {
  const trimmed = name.trim();
  return trimmed ? { project: trimmed, code: trimmed, cwd: "" } : null;
}

/**
 * 関係プロジェクト名そのものをタイトル/本文から照合する (大文字小文字は区別しない)。
 * 子会社の担当プロジェクトは project code registry に載っていないことがあるため、
 * registry 解決の後段としてこちらでも引っ掛ける。 複数一致は最長名を採る。
 */
function matchSubsidiaryProjectInText(
  title: string,
  body: string,
  projects: readonly string[],
): ForumProjectTarget | null {
  const haystack = `${title}\n${body}`;
  const matched = projects
    .map((name) => name.trim())
    .filter((name) => {
      if (!name) return false;
      // Registry resolver と同じ識別子境界に限定する。単純な includes だと、例えば
      // project "AI" が "maintain" に一致して別 repository を暗黙選択してしまう。
      return new RegExp(
        `(^|[^a-z0-9_])${escapeRegExp(name)}([^a-z0-9_]|$)`,
        "i",
      ).test(haystack);
    })
    .sort((a, b) => b.length - a.length)[0];
  return matched ? asSubsidiaryProjectTarget(matched) : null;
}

function escapeRegExp(value: string): string {
  return value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
}

async function fetchStarterWithRetry(
  thread: Pick<ForumSpawnThread, "fetchStarterMessage">,
  wait: ((ms: number) => Promise<void>) | undefined,
): Promise<{ content: string } | null> {
  const sleep = wait ?? ((ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms)));
  for (let attempt = 0; attempt < 3; attempt += 1) {
    try {
      const starter = await thread.fetchStarterMessage();
      if (starter) return starter;
    } catch {
      // ThreadCreate can precede starter message visibility and Discord may answer
      // Unknown Message instead of null. Treat both forms as the same short race.
    }
    if (attempt < 2) await sleep(200 * (attempt + 1));
  }
  return null;
}

function appliedTagNames(state: ForumTagState): string[] {
  const selected = new Set(state.appliedTags);
  return state.availableTags.filter((tag) => selected.has(tag.id)).map((tag) => tag.name);
}

function activeRuntimeRuleNames(state: ForumTagState): string[] {
  const selected = new Set(state.appliedTags);
  const allowed = new Set<string>(SESSION_RUNTIME_RULE_TAG_NAMES);
  return state.availableTags
    .filter((tag) => selected.has(tag.id) && allowed.has(tag.name))
    .map((tag) => tag.name);
}

async function reply(deps: ForumSpawnDeps, thread: ForumSpawnThread, content: string): Promise<void> {
  await deps.postToThread(thread.id, content.slice(0, 1900));
}
