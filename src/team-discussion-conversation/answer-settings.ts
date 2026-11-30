import { normalizeNotionId } from "../rules/notion-map-rules.js";

export const DISCUSSION_NOTION_PAGES_KEY = "team_discussion_notion_pages";

const initialPages: Readonly<Record<string, string>> = {
  team_63cc334401314b27bc28d48a4697b2c3: "42839cbfbab981779c27db37e9730f75",
  team_8d0db01580324225a753b541b6c7542e: "42839cbfbab9812bb516fbb37a8ba853",
  team_7af03a43ec0a4de9a3e4196bfdb104bf: "42839cbfbab981b88b7ef654ff7b18a0",
};

export function discussionNotionPage(setting: string | null, teamId: string): string | null {
  const pages: unknown = setting === null ? initialPages : JSON.parse(setting);
  if (!pages || typeof pages !== "object" || Array.isArray(pages)) throw new Error("Invalid discussion Notion pages setting");
  if (!Object.hasOwn(pages, teamId)) return null;
  const value = (pages as Record<string, unknown>)[teamId];
  const id = typeof value === "string" && /^(?:[\da-f]{32}|[\da-f]{8}(?:-[\da-f]{4}){3}-[\da-f]{12})$/i.test(value)
    ? normalizeNotionId(value) : null;
  if (!id) throw new Error("Invalid discussion Notion page ID");
  return id;
}
