/**
 * 連合の起動・注入・回答で「操作した人 = 拠点の持ち主」を照合する (純関数のみ)。
 *
 * 個人契約で動く拠点のセッションへ AI 実行系の指令 (起動・返信の注入・質問への回答) を送れるのは、
 * 操作した人が拠点の持ち主本人のときだけ (設計 v0.4 §6 不変条件、 別アカウント方針レビュー C3)。
 * 照合は本社と拠点の両側で行い、 拠点は本社の判定を信用しない。
 *
 * - 本社: 拠点が hello で名乗った持ち主の写し (`owner_ids`) と、 本社が Discord で確かめた操作者を比べる。
 *   写しが無い (古い拠点) ときは渡さない。
 * - 拠点: 自分の env (`CONCORDIA_OWNER_*`) で決まる持ち主と、 本社が載せた操作者 (`actor`) を比べる。
 *   `actor` が無い (古い本社) ときは受け付けない (fail-closed)。
 *
 * 限界: 拠点は本社が名乗った `actor` を照合するだけで、 本社が本当にその人の操作を受けたかは確かめられない。
 * 本社の配線の誤り (照合漏れ・取り違え) は拠点で止まるが、 本社そのものが乗っ取られたときは止まらない。
 * 署名付きの認可 (設計 v0.4 段階 3) を入れるまで残るリスク。
 *
 * @implements spec/feature/federation-link.md §操作した人の照合 (SPEC-FED-OWNER-CHECK)
 */
import { z } from "zod";
import { isOwnerBy, type InputAuthorityResolver, type OwnerPlatform, type OwnerPrincipal } from "../staff/owner-principal.js";

/** 指令を起こした操作者 (本社が認証済みのイベントから取った platform と user id)。 */
export interface FederationActor {
  platform: OwnerPlatform;
  user_id: string;
}

export const federationActorSchema = z.object({
  platform: z.enum(["discord", "slack"]),
  user_id: z.string().min(1).max(100),
}).strict();

/** hello で名乗る持ち主の写しの上限 (持ち主は数人を想定)。 */
export const SITE_OWNER_IDS_MAX = 20;
export const siteOwnerIdsSchema = z.array(federationActorSchema).max(SITE_OWNER_IDS_MAX);

export type SiteActorDenial =
  | "actor_missing"
  | "actor_mismatch"
  | "not_site_owner"
  | "site_owner_unknown"
  /** 拠点は当面 Discord の操作者だけを受ける (Slack の経路は本社に無い)。 */
  | "unsupported_platform"
  /** 本社が積んでから期限 (`expires_at`) を過ぎた指令、 または期限の無い指令。 */
  | "expired";
export type SiteActorDecision = { ok: true } | { ok: false; reason: SiteActorDenial };

/**
 * 拠点側の照合。 `expectedDiscordUserId` は payload の author_id (Discord の発言者・起動者)。
 * actor が Discord のときは author_id と一致しなければ拒否する (載せ間違い・すり替えを通さない)。
 */
export function checkSiteActor(
  resolver: InputAuthorityResolver | undefined,
  actor: FederationActor | undefined,
  expectedDiscordUserId?: string | null,
): SiteActorDecision {
  if (!actor) return { ok: false, reason: "actor_missing" };
  if (actor.platform !== "discord") return { ok: false, reason: "unsupported_platform" };
  if (actor.platform === "discord" && expectedDiscordUserId != null && actor.user_id !== expectedDiscordUserId) {
    return { ok: false, reason: "actor_mismatch" };
  }
  return isOwnerBy(resolver, actor.platform, actor.user_id) ? { ok: true } : { ok: false, reason: "not_site_owner" };
}

/**
 * 本社側の照合。 `declaredOwners` は拠点が hello で名乗った持ち主の写し。 null は名乗りが無い (古い拠点・未接続のまま
 * 本社が再起動した) ことを表し、 渡さない。 空配列は「拠点の持ち主が未設定」で、 拠点側でも誰も通らないので渡さない。
 */
export function checkHqSiteActor(
  declaredOwners: readonly FederationActor[] | null,
  actor: FederationActor | null,
): SiteActorDecision {
  if (!actor || !actor.user_id.trim()) return { ok: false, reason: "actor_missing" };
  if (declaredOwners === null || declaredOwners.length === 0) return { ok: false, reason: "site_owner_unknown" };
  const matched = declaredOwners.some((owner) => owner.platform === actor.platform && owner.user_id === actor.user_id.trim());
  return matched ? { ok: true } : { ok: false, reason: "not_site_owner" };
}

/**
 * 拠点が hello で名乗る持ち主の写し。 本社が照合に使うのは Discord の操作者だけなので、 Discord の ID だけを送る
 * (Slack の ID は本社へ出さない)。 許した相手 (trusted) は含めない。
 */
export function siteOwnerIdsOf(principal: OwnerPrincipal): FederationActor[] {
  return [...principal.owners.discord].map((user_id) => ({ platform: "discord" as const, user_id })).slice(0, SITE_OWNER_IDS_MAX);
}

/** 本社が積んだ指令 (起動・発言・回答) を拠点が実行してよい期間 (秒)。 */
export const REMOTE_COMMAND_TTL_SEC = 10 * 60;
/** 本社と拠点の時計のずれとして許す幅 (秒)。 */
export const REMOTE_COMMAND_CLOCK_SKEW_SEC = 2 * 60;

/**
 * 期限の過ぎた指令か。 期限が無い (古い本社) ものも過ぎたものとして扱う。 期限が先すぎる (今から TTL と
 * 時計のずれの幅を足したより後) ものも、 本社が期限を延ばして古い指令を生かすのを防ぐため受け付けない。
 */
export function isRemoteCommandExpired(expiresAt: number | undefined, nowSec: number): boolean {
  if (expiresAt === undefined || expiresAt < nowSec) return true;
  return expiresAt - nowSec > REMOTE_COMMAND_TTL_SEC + REMOTE_COMMAND_CLOCK_SKEW_SEC;
}

/** 拒否を本社のスレッドへ伝える文。 ID や持ち主の一覧は書かない。 */
export function siteActorDenialMessage(reason: SiteActorDenial, action: string): string {
  switch (reason) {
    case "actor_missing":
      return `本社の Cc が操作した人を載せていないため、拠点で${action}を受け付けませんでした。本社の Cc を更新してください。`;
    case "actor_mismatch":
      return `操作した人の記録が食い違っているため、拠点で${action}を受け付けませんでした。`;
    case "not_site_owner":
      return `拠点の持ち主ではない人の操作のため、拠点で${action}を受け付けませんでした。`;
    case "site_owner_unknown":
      return `拠点の持ち主を確かめられないため、${action}を拠点へ渡していません (拠点の Cc が古いか、未接続です)。`;
    case "unsupported_platform":
      return `拠点は Discord 以外からの操作を受け付けないため、${action}を受け付けませんでした。`;
    case "expired":
      return `本社で受けてから時間が経っている (または本社の Cc が古い) ため、拠点で${action}を行いませんでした。必要なら操作し直してください。`;
  }
}

/**
 * 本社で Discord の発言・回答を拠点へ渡した結果。 `denied` は拠点へ渡すべき発言だったが照合で止めたもの
 * (本社の会話として扱わず、 止めたことを返す)。 `none` は拠点の扱いではない (本社で扱う)。
 * `dropped` は拠点の部署・拠点タグの場所だが本社が配送したスレッドではないもの (どこにも渡さず、 返信もしない)。
 */
export type FederationIngressRouteResult =
  | { kind: "routed" }
  | { kind: "none" }
  | { kind: "dropped" }
  | { kind: "denied"; reason: SiteActorDenial; siteName: string };

/** 本社のスレッドへ返す、 拠点へ渡さなかった理由。 */
export function hqSiteRouteDenialMessage(reason: SiteActorDenial, siteName: string, action: string): string {
  switch (reason) {
    case "site_owner_unknown":
      return `拠点「${siteName}」の持ち主を確かめられないため、${action}を拠点へ渡していません (拠点の Cc が古いか、未接続です)。`;
    case "actor_missing":
      return `操作した人を確かめられないため、${action}を拠点「${siteName}」へ渡していません。`;
    default:
      return `拠点「${siteName}」の持ち主ではないため、${action}を拠点へ渡していません。拠点のセッションへの起動・返信・回答は、その拠点の持ち主だけができます。`;
  }
}
