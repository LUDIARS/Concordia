import type { CountedTask, StatusCounts } from "./status-policy.js";

export default {
  post(result: StatusCounts, items: readonly CountedTask[]): boolean {
    const unique = [...new Map(items.map(item => [item.reference, item])).values()];
    const projects = new Map<string, CountedTask[]>();
    const categories = new Map<string, CountedTask[]>();
    function add(groups: Map<string, CountedTask[]>, key: string, item: CountedTask): void {
      const group = groups.get(key);
      if (group) group.push(item);
      else groups.set(key, [item]);
    }
    for (const item of unique) {
      add(projects, item.project, item);
      for (const label of new Set(item.labels)) add(categories, label, item);
    }
    const matches = (counts: StatusCounts["total"] | undefined, tasks: readonly CountedTask[]) =>
      counts !== undefined && Object.keys(counts).length === 6
        && (["waiting", "processing", "humanReply", "implementedReview", "failed", "timedOut"] as const)
          .every(bucket => counts[bucket] === tasks.filter(task => task.bucket === bucket).length);
    return matches(result.total, unique)
      && result.projects.size === projects.size
      && [...projects].every(([project, tasks]) => matches(result.projects.get(project), tasks))
      && result.categories.size === categories.size
      && [...categories].every(([label, tasks]) => matches(result.categories.get(label), tasks));
  },
};
