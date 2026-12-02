import { DISCUSSIONS } from "./team-discussion.js";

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
