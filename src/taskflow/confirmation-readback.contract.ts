import type { confirmationReadback } from "./confirmation-policy.js";

export default {
  post(result: boolean, ...[task, patch]: Parameters<typeof confirmationReadback>): boolean {
    return result === (task !== null && task.status === patch.status && task.body === patch.description);
  },
};
