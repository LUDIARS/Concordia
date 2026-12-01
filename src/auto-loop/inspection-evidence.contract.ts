export default {
  post(result: unknown, text: string, path: string, line: number, head: string): boolean {
    const first = Math.max(0, line - 5);
    const expected = text.split("\n").slice(first, first + 60).join("\n").slice(0, 4200);
    if (!expected.trim()) return result === null;
    return !!result && typeof result === "object" && "citation" in result && "excerpt" in result
      && result.citation === `${path}:${first + 1} (${head.slice(0, 12)})`
      && result.excerpt === expected;
  },
};
