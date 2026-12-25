/**
 * チームの面 (チャンネル) の名前。 Discord の作成 (discord/team-provision.ts) と、
 * 追加チャンネル名の予約語の検査 (api/teams.ts) の両方が同じ一覧を読む。
 *
 * 名前の一覧は transport に依らない定数なので、 chat の層 (discord/) ではなくここに置く。
 */

export const DISCUSSIONS = ["チーム相談", "企画相談", "プログラマー", "デザイナー", "サウンド", "プランナー"] as const;

export const TEAM_AI_REQUEST = "AI依頼";
export const TEAM_AI_WORK = "AI作業";
export const SURFACES = ["目標", "タスクボード", ...DISCUSSIONS, "AI通知", "management", TEAM_AI_REQUEST, TEAM_AI_WORK] as const;
export type TeamSurface = typeof SURFACES[number];
export const TEAM_FORUM_SURFACE = "チーム相談";

export function teamSurfaceChannelName(surface: TeamSurface): string {
  if (surface === "management") return "管理";
  if (surface === TEAM_FORUM_SURFACE) return `${surface}フォーラム`;
  return surface;
}

export const RESERVED_TEAM_CHANNEL_NAMES: ReadonlySet<string> = new Set([
  ...SURFACES,
  ...SURFACES.map(teamSurfaceChannelName),
]);
