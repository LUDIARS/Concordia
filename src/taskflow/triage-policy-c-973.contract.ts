import type { cancellationAction } from "./triage-policy.js";

export default {
  post(result: ReturnType<typeof cancellationAction>, ...[proposal, target, kept]: Parameters<typeof cancellationAction>): boolean {
    return result !== "cancel" || (target?.id === proposal.task.id && target.status === "open" && !target.working
      && target.revision === proposal.task.revision && (!proposal.keep
        || (kept?.id === proposal.keep.id && kept.status === "open" && !kept.working && kept.revision === proposal.keep.revision)));
  },
};
