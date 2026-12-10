export default {
  post(result: unknown, candidates: unknown, enabled: unknown, categories?: ReadonlySet<string>): boolean {
    if (!Array.isArray(result) || !Array.isArray(candidates) || !(enabled instanceof Set)) return false;
    const rank = (priority: string) => ["critical", "high", "urgent"].includes(priority)
      ? 0 : priority === "medium" ? 1 : priority === "low" ? 2 : 3;
    const expected = candidates.filter((task) => task.status === "pending" && !task.title.startsWith("[確認]") && (enabled.has(task.project)
      || (task.category ?? "").split(",").some((label: string) => categories?.has(label.trim()))));
    return expected.length === result.length && expected.every((task) => result.includes(task))
      && result.every((task, i) => {
        if (i === 0) return true;
        const previous = result[i - 1];
        return rank(previous.priority) < rank(task.priority) ||
          (rank(previous.priority) === rank(task.priority) && Date.parse(previous.createdAt) <= Date.parse(task.createdAt));
      });
  },
};
