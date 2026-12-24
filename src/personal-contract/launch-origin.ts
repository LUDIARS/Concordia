import { isTendentiaGrokCallName, TENDENTIA_GROK_PRODUCT } from "./tendentia-grok.js";

/**
 * 個人契約 (この PC の CLI ログイン) で AI を動かしてよいかを、起点 (`origin`) から決める純関数。
 *
 * 起点は設計 v0.4 第 1 部 §6 の 3 値:
 *  - `self`: 持ち主本人の認証済み操作が直接の引き金で、1 操作 1 入力のもの。
 *  - `self-automation`: 本人が設定したものでも、連鎖・定時・再試行・リアクション起点・自動継続・停滞時の注入。
 *  - `other`: 他人・組織のイベントと Cc 自身の推論。
 *
 * 個人契約で動かせるのは `self` だけ。それ以外は別アカウント (組織名義の API キー) へ回す。
 * 別アカウントの対話セッションを起動する経路はまだ無い (T9b は相談だけを API の直接呼び出しへ移した) ので、それまでは起動を断る。
 * 個人ログインへ落とさない (fail-closed)。
 *
 * @implements spec/feature/personal-contract-auto-stop.md
 */

export type LaunchOrigin = "self" | "self-automation" | "other";

export type PersonalContractRoute =
  | { route: "personal" }
  | { route: "separate-account" }
  | { route: "refused"; reason: string };

/**
 * 別アカウントで対話セッション・委託を起動する経路が配線済みか。
 * 今は false 固定 (対話セッション・委託の別アカウントの起動の仕組みはまだ無い)。それができたらこの値を外し、`separate-account` の
 * 振り分けを起動側に配線したところで、止めた機能を別アカウントで再開できる。
 */
export const SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED = false;

/** 断るときにログ・API 応答へ出すエラーの接頭辞。呼び出し側はこれで判別する。 */
export const PERSONAL_CONTRACT_REFUSED = "personal_contract_unattended_launch_refused";

/**
 * 個人プロダクトとして個人契約での無人起動 (`self-automation`) を許す起動の一覧。
 * 持ち主が自分の用途の処理だと決めたものだけを名前で載せる。足すときは持ち主の決定と仕様
 * (spec/feature/personal-contract-auto-stop.md「個人プロダクト」) を一緒に直す。
 * - `gen5-calliope`: Gen5 ループの Calliope のスキルの実行 (振り分け・潮流の開閉・仕様の同期)。neco 2026-12-13。
 * - `gen5-implement`: Gen5 ループで Cc が Actio のタスクを実装させる対話セッション (ソロモード)。neco 2026-12-14。
 * - `tendentia-grok`: Tendentia が Grok に頼む 8 つの委託 (tendentia-grok.ts の委託名だけ)。K.M. 2026-12-25。
 */
export const PERSONAL_PRODUCT_LAUNCHES = ["gen5-calliope", "gen5-implement", TENDENTIA_GROK_PRODUCT] as const;
export type PersonalProductLaunch = (typeof PERSONAL_PRODUCT_LAUNCHES)[number];

function isPersonalProductLaunch(value: string | null | undefined): value is PersonalProductLaunch {
  return typeof value === "string" && (PERSONAL_PRODUCT_LAUNCHES as readonly string[]).includes(value);
}

/**
 * 起点からどの契約で動かすかを決める。`separateAccountRoute` は別アカウントで起動できる経路が
 * 配線済みかどうか (T9a の時点では常に false)。不明な起点は `other` と同じに扱う。
 * `personalProduct` が個人プロダクトの一覧にあれば、`self-automation` でも個人契約で動かす
 * (別アカウントより先に選ぶ。持ち主の決定で個人の用途として扱うため)。`other` は個人プロダクトでも断る。
 */
export function decidePersonalContractRoute(input: {
  origin: LaunchOrigin | null | undefined;
  separateAccountRoute: boolean;
  personalProduct?: string | null;
}): PersonalContractRoute {
  const origin = input.origin ?? "other";
  if (origin === "self") return { route: "personal" };
  if (origin === "self-automation" && isPersonalProductLaunch(input.personalProduct)) return { route: "personal" };
  if (input.separateAccountRoute) return { route: "separate-account" };
  return { route: "refused", reason: personalContractRefusalMessage(origin) };
}

export function personalContractRefusalMessage(origin: LaunchOrigin): string {
  return `${PERSONAL_CONTRACT_REFUSED}: origin=${origin}。持ち主本人の直接の操作ではない起動は、`
    + "別アカウント (組織名義の API キー) で動かすまで止めています (spec/feature/personal-contract-auto-stop.md)";
}

/**
 * 起動の起点を残すセッションの metadata のキー。Cc が起動の記録 (pending-delegation-spawns) から焼く。
 * セッションの開始・更新の API からは書けない (api/sessions/shared.ts の保護キー)。
 */
export const LAUNCH_ORIGIN_METADATA_KEY = "launch_origin";

/**
 * 個人契約のまま起動してよいかだけを返す (別アカウントへ回す経路を持たない呼び出し側用)。
 * 起動してよければ null、断るなら理由を返す。
 */
export function personalContractLaunchRefusal(
  origin: LaunchOrigin | null | undefined,
  personalProduct?: string | null,
): string | null {
  const decision = decidePersonalContractRoute({ origin, separateAccountRoute: SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED, personalProduct });
  if (decision.route === "personal") return null;
  if (decision.route === "refused") return decision.reason;
  // 別アカウントの経路が配線済みでも、この呼び出し側は個人ログインでしか起動できないので断る。
  return personalContractRefusalMessage(origin ?? "other");
}

/**
 * 個人契約の残量 (使用率) で振り分けてよいか。持ち主本人の作業 (origin=self) を本人の契約の残量で
 * 振り分けるのは可。他人起点・無人・組織の処理を個人の残量で振り分けるのは不可 (neco 決定 2026-12-06)。
 */
export function personalQuotaRoutingAllowed(origin: LaunchOrigin | null | undefined): boolean {
  return origin === "self";
}

/**
 * 個人契約で止めた機能の設定 (依頼窓口・Genius の自動回答など) の実効値。別アカウントで動かす経路ができるまでは
 * 保存値 (DB の ON) によらず OFF。設定画面はこの値を実効値として表示し、理由を添える。
 */
export function personalContractStoppedSetting(note: string): { value: false; note: string } | null {
  return SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED ? null : { value: false, note };
}

/** 保存値 (ON/OFF) から実効値を返す。別アカウントの経路ができるまでは常に OFF。 */
export function personalContractStoppedFlag(stored: boolean): boolean {
  return stored && SEPARATE_ACCOUNT_SESSION_ROUTE_WIRED;
}

/**
 * DelegationService の `refuseLaunch` に渡す本番の判定。
 * 委託で個人プロダクトとして通すのは `tendentia-grok` の委託名だけ。Gen5 の名前は委託では使えない (名乗っても `self` 以外は断る)。
 */
export function personalContractDelegationGate(
  input: { origin?: LaunchOrigin; personal_product?: string | null; call_name?: string },
): string | null {
  const product = input.personal_product === TENDENTIA_GROK_PRODUCT && isTendentiaGrokCallName(input.call_name)
    ? TENDENTIA_GROK_PRODUCT : null;
  return personalContractLaunchRefusal(input.origin, product);
}
