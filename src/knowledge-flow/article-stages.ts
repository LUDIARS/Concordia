/**
 * 記事 1 件の委託の段階 (spec/feature/slack-knowledge-flow.md KF-7 / KF-8)。
 *
 * どの委託をどの入力で呼ぶか、 保存された結果をどう読むかを決める。 起動と待ち方は stage-delegation.ts。
 * 保存先は `<記事の保存先>/<記事番号>/g<世代>/`。 世代はレビュー画面の再分析で進む。
 */

import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { z } from "zod";
import {
    CLAUDE_KNOWLEDGE_EVALUATION, CLAUDE_NOTION_KNOWLEDGE_ARTICLE, GROK_KNOWLEDGE_ARTICLE, GROK_KNOWLEDGE_RESEARCH,
} from "../delegation/knowledge-article-templates.js";
import { parseSavedEvaluation, toPage, type Evaluation, type Page } from "./article-analysis.js";
import { isNotionSource } from "./notion-article-source.js";
import type { StageRequest } from "./stage-delegation.js";

/** 裏付けの検索の方向。 この順に 1 件ずつ委託する。 */
export const RESEARCH_DIRECTIONS = ["主張を支持する独立資料", "反例・成立条件を限定する資料"] as const;

const RUBRIC_PATH = fileURLToPath(new URL("../../skills/knowledge-article-evaluation/SKILL.md", import.meta.url));

export interface ArticleScope {
    id: number;
    url: string;
    /** 再分析で進む世代。 */
    generation: number;
    /** 失敗の回数。 同一キーに入れて、 失敗のあとは新しい委託を起動させる。 */
    attempt: number;
    /** 記事の保存先 (絶対パス)。 */
    root: string;
}

export function articleDir(scope: ArticleScope): string {
    return join(scope.root, String(scope.id), "g" + scope.generation);
}

function key(scope: ArticleScope, stage: string): string {
    return `knowledge-flow:${scope.id}:g${scope.generation}:${stage}:a${scope.attempt}`;
}

/** 本文の取得経路。 Notion は Claude の Notion コネクタ、 それ以外 (X・ふつうの Web ページ) は Grok。 */
export function articleCallName(url: string): string {
    return isNotionSource(url) ? CLAUDE_NOTION_KNOWLEDGE_ARTICLE : GROK_KNOWLEDGE_ARTICLE;
}

/** 委託先が保存した Markdown (# 題 / ## 原文 / ## 要約) から原文を取り出す。 形が違えば null。 */
export function parseSavedArticle(markdown: string, url: string): Page | null {
    const text = markdown.replace(/\r\n/g, "\n");
    const title = /^#[ \t]+(.+)$/m.exec(text)?.[1]?.trim();
    const original = /^##[ \t]*原文[ \t]*\n([\s\S]*?)(?=^##[ \t]*要約|(?![\s\S]))/m.exec(text)?.[1]?.trim();
    if (!original) return null;
    return toPage(url, (title ?? original.split("\n")[0]).slice(0, 200), original);
}

export function fetchStage(scope: ArticleScope): StageRequest<Page> {
    const savePath = join(articleDir(scope), "article.md");
    return { key: key(scope, "fetch"), callName: articleCallName(scope.url), savePath,
        args: { url: scope.url, save_path: savePath }, parse: text => parseSavedArticle(text, scope.url) };
}

const research = z.object({
    notes: z.string(),
    sources: z.array(z.object({ url: z.string().url(), title: z.string(), text: z.string().min(1) })),
});
export interface ResearchFinding {
    notes: string;
    sources: Page[];
}

export function parseSavedResearch(text: string): ResearchFinding | null {
    try {
        const parsed = research.safeParse(JSON.parse(text));
        if (!parsed.success) return null;
        return { notes: parsed.data.notes, sources: parsed.data.sources.slice(0, 8).map(s => toPage(s.url, s.title, s.text)) };
    }
    catch {
        return null;
    }
}

export function researchStage(scope: ArticleScope, direction: number): StageRequest<ResearchFinding> {
    const savePath = join(articleDir(scope), `research-${direction}.json`);
    return { key: key(scope, "research-" + direction), callName: GROK_KNOWLEDGE_RESEARCH, savePath,
        args: { article_path: join(articleDir(scope), "article.md"), direction: RESEARCH_DIRECTIONS[direction], save_path: savePath },
        parse: parseSavedResearch };
}

/** 評価の入力ファイル。 ワーカーが記事・資料・比較対象を書き、 委託先が読む。 */
export function evaluationInputPath(scope: ArticleScope): string {
    return join(articleDir(scope), "evaluation-input.json");
}

export function evaluationStage(scope: ArticleScope): StageRequest<Evaluation> {
    const savePath = join(articleDir(scope), "evaluation.json");
    return { key: key(scope, "evaluation"), callName: CLAUDE_KNOWLEDGE_EVALUATION, savePath,
        args: { rubric_path: RUBRIC_PATH, input_path: evaluationInputPath(scope), save_path: savePath },
        parse: parseSavedEvaluation };
}
