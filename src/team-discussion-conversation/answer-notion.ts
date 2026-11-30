import { createMcpNotionSource, type NotionToolRunner } from "../rules/notion-source-mcp.js";
import { searchDiscussionNotion } from "./answer-notion-search.js";
import type { DiscussionMaterial } from "./answer-policy.js";
import type { DiscussionNotionSources } from "./answer-settings.js";

const SUMMARY_TITLE = "AIまとめ(企画案・提案・仕様)";
const isSummaryTitle = (title: string) => title.normalize("NFKC").replace(/\s/g, "") === SUMMARY_TITLE;
const limits = { pageTextBytes: 64_000, maxChildren: 100 };

function summarySection(text: string): string | null {
  const lines = text.split(/\r?\n/);
  const heading = /^(#{1,6})\s+(.+)$/;
  const start = lines.findIndex(line => isSummaryTitle(heading.exec(line)?.[2] ?? line));
  if (start < 0) return null;
  const depth = heading.exec(lines[start]!)?.[1]?.length ?? 1;
  const end = lines.findIndex((line, index) => index > start && (heading.exec(line)?.[1]?.length ?? Infinity) <= depth);
  return lines.slice(start + 1, end < 0 ? undefined : end).join("\n").trim();
}

async function readDiscussionNotionSummary(id: string, runner: NotionToolRunner): Promise<DiscussionMaterial> {
  const source = createMcpNotionSource({ timeoutMs: 45_000, runner: async (prompt, options) => {
    const result = await runner(prompt + "\n本文の見出し階層は Markdown で保存し、断片番号と原文の表記を保つ。", options);
    if (!result.ok) throw new Error("Notion MCP failed");
    return result;
  } });
  const page = await source.fetchPage({ id, url: null }, limits);
  if (!page) throw new Error("Discussion Notion page unavailable");
  const url = page.url ?? `https://www.notion.so/${page.id}`;
  if (isSummaryTitle(page.title)) return { pageId: page.id, title: page.title, text: page.text, url };
  const section = summarySection(page.text);
  if (section) return { pageId: page.id, title: page.title.slice(0, 100), text: section, url };
  const children = page.children.filter(child => child.title && isSummaryTitle(child.title));
  if (children.length !== 1 || !children[0]) throw new Error("Discussion Notion summary unavailable or ambiguous");
  const child = await source.fetchPage({ id: children[0].id, url: null }, limits);
  if (!child || !isSummaryTitle(child.title)) throw new Error("Discussion Notion summary unavailable");
  return { pageId: child.id, title: child.title, text: child.text, url: child.url ?? `https://www.notion.so/${child.id}` };
}

export async function readDiscussionNotionMaterial(
  sources: DiscussionNotionSources, question: string, runner: NotionToolRunner,
): Promise<DiscussionMaterial[]> {
  const summary = await readDiscussionNotionSummary(sources.summaryPageId, runner);
  const articles = await searchDiscussionNotion(question, sources.rootPageIds, runner);
  return [summary, ...articles.filter(article => article.pageId !== summary.pageId)];
}
