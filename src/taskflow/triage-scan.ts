import { randomUUID } from "node:crypto";
import type { ActioBinding } from "./actio-binding.js";
import { classifyTriageTasks, TRIAGE_LABEL, type TriageTask } from "./triage-policy.js";
import type { TriageProjectReport, TriageReport } from "./triage-report.js";
import type { TriageProposal } from "./triage-repository.js";
import type { ConfirmationProject } from "./confirmation-repository.js";

const PROJECT_BUDGET_MS = 90_000;
const PROJECT_CONCURRENCY = 4;

export function triageBindingKey(binding: ActioBinding): string {
  return JSON.stringify([binding.projectId, binding.ownerId, binding.teamId, binding.subsidiaryId]);
}

/** Returns on expiry, and hands the signal to the reader to prevent starting later pages. */
export async function withinTriageBudget<T>(read: (signal: AbortSignal) => Promise<T>): Promise<T> {
  const controller = new AbortController();
  let timer: ReturnType<typeof setTimeout> | undefined;
  try {
    const timeout = new Promise<never>((_resolve, reject) => {
      timer = setTimeout(() => {
        controller.abort();
        reject(new TriageTimeout());
      }, PROJECT_BUDGET_MS);
    });
    return await Promise.race([read(controller.signal), timeout]);
  } finally {
    clearTimeout(timer);
  }
}

class TriageTimeout extends Error {}

export async function scanTriage(input: {
  date: string; now: number;
  bindings(): Promise<readonly ActioBinding[]>;
  list(binding: ActioBinding, signal: AbortSignal): Promise<TriageTask[]>;
}): Promise<{ report: TriageReport; proposals: TriageProposal[]; confirmations: ConfirmationProject[] }> {
  const report: TriageReport = { date: input.date, projects: [], discoveryFailed: false, proposalCount: 0 };
  const proposals: TriageProposal[] = [];
  const confirmations: ConfirmationProject[] = [];
  let bindings: readonly ActioBinding[];
  try {
    bindings = await withinTriageBudget(() => input.bindings());
  } catch {
    return { report: { ...report, discoveryFailed: true }, proposals, confirmations };
  }
  const inspect = async (binding: ActioBinding) => {
    const project: TriageProjectReport = { project: binding.project, entries: [] };
    const confirmation: ConfirmationProject = { name: binding.project, bindingKey: triageBindingKey(binding), items: [] };
    const drafts = new Map<string, TriageProposal>();
    try {
      const tasks = await withinTriageBudget(signal => input.list(binding, signal));
      for (const { task, category, reason, keep } of classifyTriageTasks(tasks, input.now)) {
        project.entries.push({ id: task.id, title: task.title, category, reason });
        if (category === "review") confirmation.items.push({ id: task.id, title: task.title, revision: task.revision, prs: task.prs });
        if (category !== "unmet" && category !== "duplicate") continue;
        const plan = drafts.get(category) ?? {
          id: randomUUID(), date: input.date, project: binding.project, bindingKey: triageBindingKey(binding),
          label: TRIAGE_LABEL[category], items: [],
        };
        plan.items.push({ task: { id: task.id, title: task.title, revision: task.revision }, reason,
          ...(keep ? { keep: { id: keep.id, title: keep.title, revision: keep.revision } } : {}) });
        drafts.set(category, plan);
      }
    } catch (error) {
      const errorCode = error instanceof TriageTimeout ? "timeout" : "unavailable";
      return { project: { ...project, entries: [], error: errorCode } satisfies TriageProjectReport,
        confirmation: { ...confirmation, items: [], error: errorCode } satisfies ConfirmationProject, drafts: [] };
    }
    return { project, confirmation, drafts: [...drafts.values()] };
  };
  for (let index = 0; index < bindings.length; index += PROJECT_CONCURRENCY) {
    for (const outcome of await Promise.all(bindings.slice(index, index + PROJECT_CONCURRENCY).map(inspect))) {
      report.projects.push(outcome.project);
      confirmations.push(outcome.confirmation);
      proposals.push(...outcome.drafts);
    }
  }
  report.proposalCount = proposals.length;
  return { report, proposals, confirmations };
}
