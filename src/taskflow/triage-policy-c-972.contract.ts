import type { classifyTriageTasks } from "./triage-policy.js";

export default {
  post(result: ReturnType<typeof classifyTriageTasks>, ...[tasks]: Parameters<typeof classifyTriageTasks>): boolean {
    return result.length === tasks.length && result.every(item => !item.keep
      || (item.category === "duplicate" && item.task.id !== item.keep.id
        && item.task.title === item.keep.title && item.task.body === item.keep.body));
  },
};
