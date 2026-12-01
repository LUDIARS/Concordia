export default {
  post(result: unknown, task: { project: string; category?: string | null },
    projects: ReadonlySet<string>, categories: ReadonlySet<string>): boolean {
    const labels = (task.category ?? "").split(",").map(label => label.trim()).filter(Boolean);
    return result === (projects.has(task.project) || labels.some(label => categories.has(label)));
  },
};
