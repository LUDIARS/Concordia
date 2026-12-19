/**
 * 走っているセッションへの inject を、出所 (`source`) から起点に分類し、個人契約のセッションへ
 * 渡してよいかを決める純関数。
 *
 * 許可リスト方式。個人契約のセッションへ渡してよい (`self`) のは次だけで、それ以外は断る
 * (設計 v0.4 第 1 部 §5.1・§6。新しい出所は、ここに足すまで個人契約のセッションへ届かない)。
 *
 *  1. 持ち主の発言: `discord:<id>:…` / `slack:<id>:…` のうち、ID を持ち主の判定器で引き直して owner のもの。
 *  2. WebUI からの持ち主の入力 (`web-ui`)。受け口 (relay) で管理トークンを確かめたものだけがこの出所を名乗れる。
 *  3. 本文を持たない Enter キーの送出 (`discord-enter` など)。前の入力の確定だけで、新しい指示を足さない。
 *  4. 起動に付く配信: 作業方針 (`cc-session-work-policy`)・プロジェクトのルール (`cc-project-rules`)・
 *     起動に付く依頼文 (`auto:launch-brief`・`delegation-prompt`)・セッション終了の指示 (`auto:session-end`)。
 *     起動そのものが起点の判定を通っているので、その付帯物として通す。
 *  5. 持ち主の引継ぎ・再起動の配信: `auto:launch-brief-notice`・`auto:relictor-handoff`・`auto:handover-handoff`・
 *     `handover-handoff-request` (と Enter)。引継ぎは起点の判定を通った操作 (self) だけが起こす。
 *
 * 断るもの (例): 自動継続・停滞時の注入・言語ガード・管制・委託の連鎖 (`delegation:*`)・taskflow・Revisor の
 * 通知・リアクション起点・バグ報告・経営・エラー自動修正・テスト交通整備・コンパクションの文脈の再注入・
 * 持ち主でない人の発言・出所の無い inject。
 *
 * @implements spec/feature/personal-contract-auto-stop.md
 */

import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import type { LaunchOrigin } from "./launch-origin.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:282f4a0f */
import augurContract_7008ab4f from './owner-widget-inject.contract.js'; /* augur-inject:contract-predicate:fac3fe63 */

/** WebUI のセッション入力が付ける出所。受け口で管理トークンを確かめる。 */
export const WEB_UI_INJECT_SOURCE = "web-ui";

/** 本人の iPhone ウィジェット入口が付ける出所。受け口でウィジェット呼び出し元トークンを確かめる。 */
export const OWNER_WIDGET_INJECT_SOURCE = "owner-widget";

/** 本文を持たない Enter キーの出所。HTTP からは、内部トークンを付けた Bot の要求で、本文が Enter キーそのもののときだけ受ける。 */
export const ENTER_INJECT_SOURCES: readonly string[] = Object.freeze([
  "discord-enter",
  "discord-enter-fallback",
  "slack-enter-fallback",
]);

/**
 * HTTP の受け口 (`/v1/sessions/:id/inject`) から名乗れる `self` の出所。名乗るには受け口の確認を通る:
 * `web-ui` は管理トークン、Enter キーは内部トークン (Bot の adapter) と本文が Enter キーそのもの。
 * (`discord:<id>` / `slack:<id>` の持ち主の発言は内部トークンを付けた Bot の要求だけが名乗れる。)
 */
export const HTTP_SELF_INJECT_SOURCES: readonly string[] = Object.freeze([
  // 2. WebUI からの持ち主の入力
  WEB_UI_INJECT_SOURCE,
  // 2b. 本人の iPhone ウィジェットからの入力 (ウィジェット呼び出し元トークン確認付き)
  OWNER_WIDGET_INJECT_SOURCE,
  // 3. 本文を持たない Enter キー
  ...ENTER_INJECT_SOURCES,
]);

/**
 * Cc のプロセスの中だけが付ける `self` の出所。HTTP の受け口からは名乗れない (内部トークンを付けた
 * chat-worker の取り次ぎを除く)。
 */
export const PROCESS_ONLY_SELF_INJECT_SOURCES: readonly string[] = Object.freeze([
  // 4. 起動に付く配信
  "cc-session-work-policy",
  "cc-project-rules",
  "auto:launch-brief",
  "delegation-prompt",
  "auto:session-end",
  // 5. 持ち主の引継ぎ・再起動の配信
  "auto:launch-brief-notice",
  "auto:relictor-handoff",
  "auto:handover-handoff",
  "handover-handoff-request",
  "handover-handoff-request-enter",
]);

/**
 * `self` として通す出所 (完全一致)。一覧はテストで固定する (inject-origin.test.ts)。
 */
export const SELF_INJECT_SOURCES: readonly string[] = Object.freeze([
  ...HTTP_SELF_INJECT_SOURCES,
  ...PROCESS_ONLY_SELF_INJECT_SOURCES,
]);

const SELF_SOURCE_SET: ReadonlySet<string> = new Set(SELF_INJECT_SOURCES);

const CHAT_SOURCE = /^(discord|slack):([^:/]+)(?::|$)/;

/**
 * inject の出所から起点を決める。持ち主の発言と許可リストの出所だけが `self`。
 * 持ち主でない人の発言は `other`、それ以外 (自動処理・出所不明) は `self-automation`。
 */
export function injectSourceOrigin(
  source: string | null | undefined,
  authority: InputAuthorityResolver | undefined,
): LaunchOrigin {
  if (!source) return "self-automation";
  if (SELF_SOURCE_SET.has(source)) return "self";
  const chat = CHAT_SOURCE.exec(source);
  if (chat) {
    const platform = chat[1] as "discord" | "slack";
    return authority?.(platform, chat[2]!) === "owner" ? "self" : "other";
  }
  return "self-automation";
}

/**
 * プロセスの中だけが使う出所か。許可リストのプロセス内の出所に加え、`auto:*`・起動に付く配信・引継ぎの依頼の
 * 名前の形をすべて含む (許可リストに無い `auto:*` も、HTTP から名乗る理由が無い)。
 */
export function isProcessOnlyInjectSource(source: string): boolean {
  return PROCESS_ONLY_SELF_INJECT_SOURCES.includes(source)
    || source.startsWith("auto:")
    || source.startsWith("handover-handoff-request");
}

/** 持ち主の発言の形 (`discord:…` / `slack:…`) か。 */
export function isChatInjectSource(source: string): boolean {
  return source.startsWith("discord:") || source.startsWith("slack:");
}

export type HttpInjectSourceRefusal =
  | { status: 400; error: "enter_source_requires_enter_key" }
  | { status: 403; error: "internal_actor_token_required" }
  | { status: 403; error: "process_only_inject_source" }
  | { status: 403; error: "widget_caller_token_required" };

/**
 * HTTP の受け口で、要求が名乗った出所を受けてよいかを決める (`web-ui` の管理トークンは受け口が別に確かめる)。
 *  - `owner-widget` は、ウィジェット呼び出し元トークンが一致した要求だけ。
 *  - Enter キーの出所は、内部トークンを付けた Bot の要求で、本文が Enter キーそのもののときだけ。
 *  - `discord:` / `slack:` の出所は、内部トークンを付けた Bot の要求だけ。
 *  - プロセスの中だけが使う出所は、内部トークンを付けた要求 (chat-worker の取り次ぎ) だけ。
 * 受けてよければ null。
 */
export function httpInjectSourceRefusal(input: {
  source: string | null | undefined;
  text: string;
  enterKeyText: string;
  internalActorVerified: boolean;
  widgetCallerVerified?: boolean;
}): HttpInjectSourceRefusal | null {
  const source = input.source;
  if (!source) return null;
  if (source === OWNER_WIDGET_INJECT_SOURCE) {
    return input.widgetCallerVerified === true ? null : { status: 403, error: "widget_caller_token_required" };
  }
  if (ENTER_INJECT_SOURCES.includes(source)) {
    if (!input.internalActorVerified) return { status: 403, error: "internal_actor_token_required" };
    return input.text === input.enterKeyText ? null : { status: 400, error: "enter_source_requires_enter_key" };
  }
  if (isChatInjectSource(source)) {
    return input.internalActorVerified ? null : { status: 403, error: "internal_actor_token_required" };
  }
  if (isProcessOnlyInjectSource(source)) {
    return input.internalActorVerified ? null : { status: 403, error: "process_only_inject_source" };
  }
  return null;
}
// @ts-expect-error augur-inject
httpInjectSourceRefusal = contract(httpInjectSourceRefusal, { ...augurContract_7008ab4f, contractId: 'owner-widget-entry-C-2206', mode: 'observe', sample: 1, where: 'src/personal-contract/inject-origin.ts:132', rule: 'contract-wrap', id: '7008ab4f' }); /* augur-inject:contract-wrap:7008ab4f */

/**
 * inject を渡してよいか。
 *  - 宛先が関所の対象外 (API で動かす相談 consult-api・別アカウントの印を持つセッション・Lictor に接続したセッション。
 *    `sessionExemptFromInjectGate`) なら、起点によらず通す。consult-api への続きの発言は T9b の仕組み
 *    (登録した相談依頼者の発言だけを渡す) が絞る。
 */
export function personalContractInjectAllowed(input: {
  source: string | null | undefined;
  authority: InputAuthorityResolver | undefined;
  targetRunsOnSeparateAccount: boolean;
}): boolean {
  if (input.targetRunsOnSeparateAccount) return true;
  return injectSourceOrigin(input.source, input.authority) === "self";
}

/**
 * inject 以外の経路で、人を介さずにセッションへ入力を渡す処理 (Genius の自動回答など) が、
 * その宛先へ渡してよいか。無人の入力は self-automation なので、別アカウントのセッションにだけ渡す。
 */
export function unattendedInputAllowed(input: { targetRunsOnSeparateAccount: boolean }): boolean {
  return input.targetRunsOnSeparateAccount;
}
