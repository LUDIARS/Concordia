import type { ActioBinding } from "./actio-binding.js";
import type { ActioWorkflowClient } from "./actio-task-client.js";
import type { ConfirmationRepository } from "./confirmation-repository.js";
import { triageBindingKey, withinTriageBudget } from "./triage-scan.js";

export async function applyConfirmations(deps: {
  repository: ConfirmationRepository;
  bindings(): Promise<readonly ActioBinding[]>;
  client: Pick<ActioWorkflowClient, "recordConfirmation">;
  ownsWork(): boolean;
  active: Set<string>;
}): Promise<void> {
  const jobs = await deps.repository.queued();
  if (!jobs.length) return;
  const bindings = await withinTriageBudget(deps.bindings).catch(() => [] as readonly ActioBinding[]);
  const results = await Promise.allSettled(jobs.map(async job => {
    if (!deps.ownsWork() || !await deps.repository.claim(job.id)) return;
    deps.active.add(job.id);
    try {
      const matching = bindings.filter(binding => triageBindingKey(binding) === job.bindingKey);
      const [binding] = matching;
      const result = binding && matching.length === 1
        ? await deps.client.recordConfirmation(binding, { id: job.taskId, title: job.title, revision: job.revision }, job, deps.ownsWork)
          .catch(() => "unknown" as const)
        : "unknown";
      await deps.repository.finish(job.id, result);
    } finally {
      deps.active.delete(job.id);
    }
  }));
  const failed = results.find(result => result.status === "rejected");
  if (failed) throw failed.reason;
}
