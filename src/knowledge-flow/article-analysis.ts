// ナレッジフローのワーカーが行う判断のうち、評価結果の検証 (spec/feature/slack-knowledge-flow.md KF-4 / KF-8)。
// 評価そのものは Cc の委託 (claude-knowledge-evaluation) が行い、ここでは引用が記事の原文と資料の本文に
// 実際にあるか、試算の数字が資料の引用にあるかを確かめて採否を絞る。
import { createHash } from "node:crypto";
import { z } from "zod";
/** 記事または裏付け資料の本文。 */
export interface Page {
    url: string;
    title: string;
    text: string;
    hash: string;
    fetchedAt?: string;
}
export function toPage(url: string, title: string, text: string, fetchedAt = new Date().toISOString()): Page {
    return { url, title, text, fetchedAt, hash: createHash("sha256").update(text).digest("hex") };
}
const categories = ["開発", "研究", "デザイン", "運用", "教育", "ビジネス", "その他"] as const;
const claim = z.object({ statement: z.string().min(1), articleQuote: z.string().min(1), sourceUrl: z.string(), sourceQuote: z.string().min(1) });
const evaluation = z.object({
    summary: z.string(), intent: z.string(), audience: z.string(), difficulty: z.string(), conditions: z.string(),
    category: z.enum(categories), tags: z.array(z.string()).max(5), verdict: z.enum(["採用候補", "保留", "除外"]),
    rationale: z.string(), comparison: z.string(), counterexamples: z.string(), effect: z.enum(["算定不能", "改善量の主張なし", "試算"]),
    claims: z.array(claim), steps: z.array(claim), technical: z.boolean(),
    measurements: z.array(z.object({ url: z.string(), quote: z.string(), control: z.number().finite(), intervention: z.number().finite(), unit: z.string().min(1), condition: z.string(), lowerBetter: z.boolean(),
        metric: z.string().min(1), basis: z.string().min(1), scenario: z.enum(["通常", "反例"]) })),
});
export type Evaluation = z.infer<typeof evaluation>;
export function verifyEvaluation(input: unknown, article: Page, sources: Page[]) {
    const value = evaluation.parse(input);
    const texts = new Map(sources.filter(p => p.hash !== article.hash).map(p => [p.url, p.text]));
    const supported = (c: z.infer<typeof claim>) => article.text.includes(c.articleQuote) && !!texts.get(c.sourceUrl)?.includes(c.sourceQuote);
    const shortfall = !value.claims.length || ![...value.claims, ...value.steps].every(supported) || (value.technical && !value.steps.length);
    if (shortfall) {
        value.verdict = "保留";
        value.rationale += " 原文または独立した出典との照合が不足しています。";
    }
    const effects = value.measurements.flatMap(m => {
        const nums = m.quote.match(/-?\d+(?:\.\d+)?/g)?.map(Number) ?? [];
        if (!texts.get(m.url)?.includes(m.quote) || !nums.includes(m.control) || !nums.includes(m.intervention) || !m.quote.includes(m.unit))
            return [];
        return [{ ...m, benefit: (m.control - m.intervention) * (m.lowerBetter ? 1 : -1) }];
    });
    if (value.effect === "試算" && !effects.length)
        value.effect = "算定不能";
    const normal = effects.find(m => m.scenario === "通常"), counter = effects.find(m => m.scenario === "反例");
    const breakEven = normal && counter && normal.url === counter.url && normal.unit === counter.unit && normal.metric === counter.metric
        && normal.basis === counter.basis && normal.lowerBetter === counter.lowerBetter && normal.benefit > 0 && counter.benefit < 0
        ? normal.benefit / (normal.benefit - counter.benefit) : null;
    return { ...value, measurements: effects, breakEven };
}
export type VerifiedEvaluation = ReturnType<typeof verifyEvaluation>;
/** レビューに出す評価の記録。 */
export interface Report {
    evaluation: VerifiedEvaluation;
    evidence: Page[];
    unavailable: string[];
}
/** 委託先が保存した評価を読む。 形が違えば null (書きかけ・失敗とみなし、 次の試行で委託し直す)。 */
export function parseSavedEvaluation(text: string): Evaluation | null {
    try {
        const parsed = evaluation.safeParse(JSON.parse(text));
        return parsed.success ? parsed.data : null;
    }
    catch {
        return null;
    }
}
