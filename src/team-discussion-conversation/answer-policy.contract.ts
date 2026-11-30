import type { DiscussionAnswer, DiscussionMaterial } from "./answer-policy.js";
import type { DiscussionAudience } from "./question-policy.js";

export default {
  post(result: DiscussionAnswer, output: string, material: readonly DiscussionMaterial[], audience: DiscussionAudience): boolean {
    let raw: { answer?: string | null; excerpts?: { pageId: string; text: string }[]; opinion?: string } | null;
    try { raw = JSON.parse(output); } catch { return result.kind === "invalid"; }
    if (!raw || !Array.isArray(raw.excerpts) || raw.excerpts.length > 3) return result.kind === "invalid";
    const opinion = typeof raw.opinion === "string" ? raw.opinion.trim() : "";
    const canUseOpinion = audience === "ai" && opinion.length > 0 && opinion.length <= 240;
    if (raw.answer === null) {
      const core = `AI の意見\n${opinion}`;
      return canUseOpinion ? result.kind === "reply" && (result.content === core
        || result.content.startsWith(`${core}\n\n参考になりそうな資料\n`)) : result.kind === "none";
    }
    const matches = raw.excerpts.map(excerpt => {
      const text = typeof excerpt?.text === "string" ? excerpt.text.trim() : "";
      return text && text.length <= 240 && material.find(page => page.pageId === excerpt.pageId && page.text.includes(text));
    });
    const answer = typeof raw.answer === "string" ? raw.answer.trim() : "";
    if (!answer || answer.length > 650 || !matches.length || matches.some(page => !page)) return result.kind === "invalid";
    return result.kind === "reply" && result.content.length <= 2000 && result.content.startsWith(answer + "\n\n")
      && matches.every((page, i) => page && result.content.includes(`${page.title}\n${raw.excerpts![i]!.text.trim()}`));
  },
};
