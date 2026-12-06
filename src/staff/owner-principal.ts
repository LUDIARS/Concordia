/**
 * Cc の持ち主 (owner principal) と、 持ち主が許した相手の識別 (純関数のみ)。
 *
 * 持ち主はこの Cc を動かしている本人。 起動・セッションの運用操作・マージ・ツールの許可・
 * AI の質問への回答などは持ち主だけが行える (spec/architecture/owner-authority-principles.md
 * 原則 1・6)。 持ち主と許した相手は env だけで決め、 設定画面・API・AI セッションからは
 * 変えられない。 env を読むのは adapter (`owner-principal-env.ts`) の役目で、 ここは
 * 渡された文字列を解釈して判定するだけにする。
 *
 * 未設定なら誰も持ち主にならない (fail-closed)。 社員名簿の役職は持ち主の判定に使わない。
 *
 * 判定は 3 段:
 *   owner   … 持ち主。 自分の Cc のすべての操作ができる。
 *   trusted … 持ち主が許した相手 (許可リスト)。 起動・承認・回答・操作の権限は一切持たない。
 *             入力の保留を飛ばせるのは、 別アカウント (組織の API キー) で動くセッションへの入力
 *             だけ。 持ち主の個人契約のセッションへの入力は、 trusted でも保留を通し持ち主が採る
 *             (neco 決定 2026-12-06)。 保留の扱いそのものは入口 (ingress) が決める。
 *   other   … それ以外。 入力は依頼として扱う。
 */

/** 持ち主の識別に使う platform。 */
export type OwnerPlatform = "discord" | "slack";

export const OWNER_PLATFORMS: readonly OwnerPlatform[] = ["discord", "slack"];

/** 発言者・操作者が持ち主から見て誰か。 */
export type InputAuthority = "owner" | "trusted" | "other";

/**
 * (platform, userId) → InputAuthority の判定器。 Discord・Slack・連合の取り次ぎの各経路は
 * この型を受け取り、 未注入なら "other" として扱う (fail-closed)。
 */
export type InputAuthorityResolver = (platform: OwnerPlatform, userId: string) => InputAuthority;

type PlatformIdSets = Readonly<Record<OwnerPlatform, ReadonlySet<string>>>;

/** 解釈し損ねた ID (形式が違う)。 起動時のログで知らせる。 */
export interface RejectedOwnerPrincipalId {
  readonly field: keyof OwnerPrincipalSource;
  readonly value: string;
}

export interface OwnerPrincipal {
  readonly owners: PlatformIdSets;
  readonly trusted: PlatformIdSets;
  readonly rejected: readonly RejectedOwnerPrincipalId[];
}

/** 持ち主と許した相手の生の指定 (カンマ・空白・セミコロン区切り)。 */
export interface OwnerPrincipalSource {
  readonly ownerDiscordIds?: string;
  readonly ownerSlackIds?: string;
  readonly trustedDiscordIds?: string;
  readonly trustedSlackIds?: string;
}

/** Discord のユーザー ID (snowflake)。 */
const DISCORD_USER_ID = /^\d{5,32}$/;
/** Slack のユーザー ID (U / W で始まる英大文字と数字)。 */
const SLACK_USER_ID = /^[UW][A-Z0-9]{2,31}$/;

const ID_PATTERN: Record<OwnerPlatform, RegExp> = {
  discord: DISCORD_USER_ID,
  slack: SLACK_USER_ID,
};

function parseIds(
  raw: string | undefined,
  platform: OwnerPlatform,
  field: keyof OwnerPrincipalSource,
  rejected: RejectedOwnerPrincipalId[],
): ReadonlySet<string> {
  const ids = new Set<string>();
  for (const token of (raw ?? "").split(/[\s,;]+/)) {
    if (!token) continue;
    if (ID_PATTERN[platform].test(token)) ids.add(token);
    else rejected.push({ field, value: token });
  }
  return ids;
}

/** 生の指定を解釈する。 形式の違う ID は持ち主にも許した相手にもせず、 rejected に残す。 */
export function parseOwnerPrincipal(source: OwnerPrincipalSource): OwnerPrincipal {
  const rejected: RejectedOwnerPrincipalId[] = [];
  return {
    owners: {
      discord: parseIds(source.ownerDiscordIds, "discord", "ownerDiscordIds", rejected),
      slack: parseIds(source.ownerSlackIds, "slack", "ownerSlackIds", rejected),
    },
    trusted: {
      discord: parseIds(source.trustedDiscordIds, "discord", "trustedDiscordIds", rejected),
      slack: parseIds(source.trustedSlackIds, "slack", "trustedSlackIds", rejected),
    },
    rejected,
  };
}

/** 誰も持ち主でない principal。 未配線の経路が使う fail-closed の既定。 */
export const NO_OWNER_PRINCIPAL: OwnerPrincipal = parseOwnerPrincipal({});

/** 持ち主が両 platform を通じて 1 人以上いるか。 */
export function hasAnyOwner(principal: OwnerPrincipal): boolean {
  return OWNER_PLATFORMS.some((platform) => principal.owners[platform].size > 0);
}

/** その platform の持ち主の ID 一覧 (通知の宛先に使う)。 */
export function ownerIdsOf(principal: OwnerPrincipal, platform: OwnerPlatform): readonly string[] {
  return [...principal.owners[platform]];
}

/** (platform, userId) の判定。 持ち主と許した相手の両方に載っていれば持ち主を優先する。 */
export function resolveInputAuthority(
  principal: OwnerPrincipal,
  platform: OwnerPlatform,
  userId: string,
): InputAuthority {
  const id = userId.trim();
  if (!id) return "other";
  if (principal.owners[platform]?.has(id)) return "owner";
  if (principal.trusted[platform]?.has(id)) return "trusted";
  return "other";
}

/** principal を束ねた判定器を作る。 */
export function bindInputAuthority(principal: OwnerPrincipal): InputAuthorityResolver {
  return (platform, userId) => resolveInputAuthority(principal, platform, userId);
}

/** 判定器から「持ち主か」を引く。 判定器が無ければ持ち主ではない (fail-closed)。 */
export function isOwnerBy(
  resolver: InputAuthorityResolver | undefined,
  platform: OwnerPlatform,
  userId: string,
): boolean {
  return resolver?.(platform, userId) === "owner";
}
