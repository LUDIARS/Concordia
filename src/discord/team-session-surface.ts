import type { Awaitable } from "../shared/awaitable.js";

export interface TeamSessionSurfaceSource {
  surfaceChannelId(teamId: string, surface: string): Awaitable<string | null>;
}

/** Pick the team's matching forum, retaining the global forum as a safe fallback. */
export async function resolveTeamSessionForumId(
  source: TeamSessionSurfaceSource,
  teamId: string | null | undefined,
  kind: "session" | "task",
  fallbackForumId: string,
): Promise<string> {
  if (!teamId) return fallbackForumId;
  return await source.surfaceChannelId(teamId, kind === "task" ? "タスク" : "セッション")
    ?? fallbackForumId;
}
