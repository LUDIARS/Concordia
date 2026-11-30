import type { CachedCorpusScope } from "../knowledge-search/corpus.js";
import { normalizeNotionId } from "../rules/notion-map-rules.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:b24aba5b */
import augurContract_fc289e1e from './answer-settings.contract.js'; /* augur-inject:contract-predicate:5d42fb72 */

export const DISCUSSION_NOTION_PAGES_KEY = "team_discussion_notion_pages";

const initialPages: Readonly<Record<string, string>> = {
  team_63cc334401314b27bc28d48a4697b2c3: "42839cbfbab981779c27db37e9730f75",
  team_8d0db01580324225a753b541b6c7542e: "42839cbfbab9812bb516fbb37a8ba853",
  team_7af03a43ec0a4de9a3e4196bfdb104bf: "42839cbfbab981b88b7ef654ff7b18a0",
};

export interface DiscussionNotionSources extends CachedCorpusScope {
  summaryPageId: string;
  rootPageIds: readonly string[];
}

export function parseDiscussionNotionPageId(value: unknown): string | null {
  return typeof value === "string" && /^(?:[\da-f]{32}|[\da-f]{8}(?:-[\da-f]{4}){3}-[\da-f]{12})$/i.test(value)
    ? normalizeNotionId(value) : null;
}

function readPageId(value: unknown): string {
  const id = parseDiscussionNotionPageId(value);
  if (!id) throw new Error("Invalid discussion Notion page ID");
  return id;
}

export function discussionNotionSources(setting: string | null, teamId: string): DiscussionNotionSources | null {
  const pages: unknown = setting === null ? initialPages : JSON.parse(setting);
  if (!pages || typeof pages !== "object" || Array.isArray(pages)) throw new Error("Invalid discussion Notion pages setting");
  if (!Object.hasOwn(pages, teamId)) return null;
  const value = (pages as Record<string, unknown>)[teamId];
  if (typeof value === "string") return {
    summaryPageId: readPageId(value), rootPageIds: [], localNotionRootPageIds: [], includeKnowledgeFlow: false,
  };
  if (!value || typeof value !== "object" || Array.isArray(value)) throw new Error("Invalid discussion Notion sources");
  const { summaryPageId, rootPageIds = [], localNotionRootPageIds = [], includeKnowledgeFlow = false } = value as Record<string, unknown>;
  if (!Array.isArray(rootPageIds)) throw new Error("Invalid discussion Notion root page IDs");
  if (!Array.isArray(localNotionRootPageIds)) throw new Error("Invalid discussion local Notion root page IDs");
  if (typeof includeKnowledgeFlow !== "boolean") throw new Error("Invalid discussion knowledge-flow setting");
  return {
    summaryPageId: readPageId(summaryPageId),
    rootPageIds: [...new Set(rootPageIds.map(readPageId))],
    localNotionRootPageIds: [...new Set(localNotionRootPageIds.map(readPageId))],
    includeKnowledgeFlow,
  };
}
// @ts-expect-error augur-inject
discussionNotionSources = contract(discussionNotionSources, { ...augurContract_fc289e1e, contractId: 'team-discussion-answer-C-637', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-settings.ts:23', rule: 'contract-wrap', id: 'fc289e1e' }); /* augur-inject:contract-wrap:fc289e1e */
