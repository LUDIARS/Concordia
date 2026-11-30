import { expect, it } from "vitest";
import { parseSavedEvaluation } from "../knowledge-flow/article-analysis.js";
import { CLAUDE_KNOWLEDGE_EVALUATION, KNOWLEDGE_ARTICLE_TEMPLATES } from "./knowledge-article-templates.js";

const prompt = KNOWLEDGE_ARTICLE_TEMPLATES.find((template) => template.call_name === CLAUDE_KNOWLEDGE_EVALUATION)!.prompt_template;

/** ワーカーが受け入れる評価の例。 依頼文はこの形を委託先に伝えなければならない。 */
const accepted = {
  summary: "要約", intent: "目的", audience: "開発者", difficulty: "中", conditions: "通常時", category: "研究", tags: ["描画"],
  verdict: "保留", rationale: "理由", comparison: "比較", counterexamples: "反例", effect: "算定不能", technical: true,
  claims: [{ statement: "主張", articleQuote: "原文", sourceUrl: "https://example.org", sourceQuote: "資料" }], steps: [],
  measurements: [{ url: "https://example.org", quote: "20 ms から 15 ms", control: 20, intervention: 15, unit: "ms", condition: "通常",
    lowerBetter: true, metric: "処理時間", basis: "1 回", scenario: "通常" }],
};

it("names every key of the evaluation the worker accepts", () => {
  expect(parseSavedEvaluation(JSON.stringify(accepted))).not.toBeNull();
  for (const key of [...Object.keys(accepted), ...Object.keys(accepted.claims[0]), ...Object.keys(accepted.measurements[0])]) {
    expect(prompt).toContain(key);
  }
});

it("spells out the closed choices and the boolean fields that delegates previously wrote as text", () => {
  for (const choice of ["開発", "研究", "デザイン", "運用", "教育", "ビジネス", "その他", "採用候補", "保留", "除外", "試算", "算定不能", "改善量の主張なし", "通常", "反例"]) {
    expect(prompt).toContain(`"${choice}"`);
  }
  expect(prompt).toMatch(/technical: [^\n]*true[^\n]*false[^\n]*真偽値/);
  expect(prompt).toMatch(/effect: [^\n]*1 つの文字列だけ/);
  // 2026-11-30 に保存された形 (technical をオブジェクト、 effect に説明を付けた文) は受け入れられない。
  expect(parseSavedEvaluation(JSON.stringify({ ...accepted, technical: { kind: "技術" } }))).toBeNull();
  expect(parseSavedEvaluation(JSON.stringify({ ...accepted, effect: "改善量の主張なし。数値の主張がない" }))).toBeNull();
});
