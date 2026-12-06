/**
 * 拠点間ワンショット調査の受付の判断 (純関数と小さな状態)。
 *
 * 調査は拠点の中を読む AI の実行なので、 受け付ける前に次を見る (別アカウント方針レビュー 重大 1)。
 * 1. 操作した人 (`actor`) が実行側の持ち主か。 AI セッション・API 発の依頼は actor を持たないので断る。
 * 2. 別アカウント (組織名義の API キー) で動かせるか。 動かせない間は、 拠点の持ち主の個人ログインで
 *    Claude を動かさないため断る (`CONCORDIA_FEDERATION_INQUIRY_ACCEPT=1` でも)。
 * 3. 依頼元ごとの回数上限 (既定 1 時間に 5 回)。
 * 受付の記録は依頼元・キー・文字数・判定だけ (本文は残さない)。
 *
 * @implements spec/feature/federation-link.md §拠点間ワンショット調査 (SPEC-FED-INQUIRY)
 */
import { checkHqSiteActor, checkSiteActor, type FederationActor, type SiteActorDecision, type SiteActorDenial } from "./site-actor.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";

export const INQUIRY_RATE_LIMIT = { max: 5, windowMs: 60 * 60 * 1000 } as const;

export type InquiryIntakeRefusal = SiteActorDenial | "separate_account_unavailable" | "rate_limited";
export type InquiryIntakeDecision = { ok: true } | { ok: false; reason: InquiryIntakeRefusal };

/** 依頼元ごとの回数の窓。 受け付けた依頼だけを数える。 */
export interface InquiryRateWindow {
  /** まだ上限に達していなければ数えて true。 */
  take(origin: string, nowMs: number): boolean;
}

export function createInquiryRateWindow(limit: { max: number; windowMs: number } = INQUIRY_RATE_LIMIT): InquiryRateWindow {
  const taken = new Map<string, number[]>();
  return {
    take(origin, nowMs) {
      const recent = (taken.get(origin) ?? []).filter((at) => nowMs - at < limit.windowMs);
      if (recent.length >= limit.max) {
        taken.set(origin, recent);
        return false;
      }
      recent.push(nowMs);
      taken.set(origin, recent);
      return true;
    },
  };
}

/** 受け付けるかの判断。 回数は他の条件をすべて満たしたときだけ数える。 */
export function decideInquiryIntake(input: {
  actor: FederationActor | undefined;
  inputAuthority: InputAuthorityResolver | undefined;
  separateAccountReady: boolean;
  takeRate: () => boolean;
}): InquiryIntakeDecision {
  const actor = checkSiteActor(input.inputAuthority, input.actor, null);
  if (!actor.ok) return actor;
  if (!input.separateAccountReady) return { ok: false, reason: "separate_account_unavailable" };
  return input.takeRate() ? { ok: true } : { ok: false, reason: "rate_limited" };
}

/**
 * 本社が拠点からの依頼を中継・実行する前の照合。 依頼した人 (`actor`) が、 依頼元の拠点が hello で名乗った持ち主に
 * 含まれるかを見る (拠点の AI セッションや持ち主でない人が、 拠点を踏み台に他の拠点を調べるのを止める)。
 * 実行側の照合 (`decideInquiryIntake`) とは別に、 本社でも止める。
 */
export function checkInquiryRelayActor(declaredOriginOwners: readonly FederationActor[] | null, actor: FederationActor | undefined): SiteActorDecision {
  return checkHqSiteActor(declaredOriginOwners, actor ?? null);
}

/** 本社で中継を断ったときの文 (英語。 調査の結果欄に入る)。 */
export function inquiryRelayRefusalMessage(reason: SiteActorDenial): string {
  return reason === "actor_missing"
    ? "inquiry refused at HQ: no human operator was attached"
    : "inquiry refused at HQ: the requester is not a declared owner of the origin site";
}

/** 依頼元へ返す断りの文 (英語。 調査の結果欄に入る)。 持ち主の一覧やパスは書かない。 */
export function inquiryRefusalMessage(reason: InquiryIntakeRefusal): string {
  switch (reason) {
    case "actor_missing":
      return "inquiry refused: no human operator was attached (requests from AI sessions or the API are not run)";
    case "not_site_owner":
    case "actor_mismatch":
    case "unsupported_platform":
      return "inquiry refused: only the owner of this Concordia can run inquiries here";
    case "site_owner_unknown":
      return "inquiry refused: the owner of this Concordia is not configured";
    case "expired":
      return "inquiry refused: the request expired";
    case "separate_account_unavailable":
      return "inquiry refused: inquiries are not run until they can use the separate (organization) account";
    case "rate_limited":
      return "inquiry refused: too many inquiries from this origin; retry later";
  }
}

/** 受付の記録 (持ち主が見るログの 1 行)。 依頼の本文は載せない。 */
export function inquiryReceiptLine(input: {
  origin: string;
  project: string | undefined;
  promptLength: number;
  decision: InquiryIntakeDecision;
}): string {
  const verdict = input.decision.ok ? "accepted" : `refused:${input.decision.reason}`;
  return `federation inquiry receipt origin=${input.origin} key=${input.project ?? "-"} prompt_chars=${input.promptLength} decision=${verdict}`;
}
