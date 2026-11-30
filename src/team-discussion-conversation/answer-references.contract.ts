import type { DiscussionMaterial } from "./answer-policy.js";

export default {
  post(result: string, content: string, _value: unknown, material: readonly DiscussionMaterial[]): boolean {
    if (result === content) return true;
    const prefix = `${content}\n\n参考になりそうな資料\n`;
    if (!content || result.length > 2000 || !result.startsWith(prefix)) return false;
    const lines = result.slice(prefix.length).split("\n");
    return lines.length <= 3 && lines.every(line => {
      const match = /^- (.+)（(一般の提案|資料: .+)） — .+$/.exec(line);
      return !!match && (match[2] === "一般の提案" || material.some(doc =>
        `資料: ${doc.title.replace(/\s+/g, " ").trim()}` === match[2] && doc.text.includes(match[1]!)));
    });
  },
};
