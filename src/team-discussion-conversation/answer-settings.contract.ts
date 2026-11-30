import type { DiscussionNotionSources } from "./answer-settings.js";

const normalize = (id: string) => id.replaceAll("-", "").toLowerCase();

export default {
  post(result: DiscussionNotionSources | null, setting: string | null, teamId: string): boolean {
    if (setting === null) return result === null || result.rootPageIds.length === 0;
    const pages = JSON.parse(setting) as Record<string, string | DiscussionNotionSources>;
    if (!Object.hasOwn(pages, teamId)) return result === null;
    const entry = pages[teamId];
    if (typeof entry === "string") return result?.summaryPageId === normalize(entry) && result.rootPageIds.length === 0;
    return entry !== undefined && result?.summaryPageId === normalize(entry.summaryPageId)
      && JSON.stringify(result.rootPageIds) === JSON.stringify([...new Set((entry.rootPageIds ?? []).map(normalize))]);
  },
};
