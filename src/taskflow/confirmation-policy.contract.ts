import type { confirmationPatch } from "./confirmation-policy.js";

export default {
  post(result: ReturnType<typeof confirmationPatch>, ...[task, target, decision]: Parameters<typeof confirmationPatch>): boolean {
    if (!result) return true;
    return task?.id === target.id && task.revision === target.revision && task.status === "open" && !task.working
      && task.title.startsWith("[確認]") && result.status === (decision.action === "confirmed" ? "done" : "open")
      && result.description.startsWith(task.body) && result.description.includes(decision.actor)
      && (decision.action !== "problem" || result.description.includes(decision.note));
  },
};
