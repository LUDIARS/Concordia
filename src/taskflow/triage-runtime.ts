import type { ActioBinding } from "./actio-binding.js";
import type { ActioWorkflowClient } from "./actio-task-client.js";
import { withActingFor } from "./actio-acting-for.js";
import { scanTriage, triageBindingKey, withinTriageBudget } from "./triage-scan.js";
import { summarizeTriage } from "./triage-report.js";
import type { TriageRepository, StoredProposal } from "./triage-repository.js";
import { startSupervisedInterval } from "../shared/loop-bulkhead.js";
import { jstMinute } from "../scheduler/agent-dispatch-policy.js";
import { applyConfirmations } from "./confirmation-application.js";
import { CONFIRMATION_PAGE_SIZE, type ConfirmationSelection } from "./confirmation-repository.js";

export const TRIAGE_QUESTION_OWNER = "concordia:actio-triage";
export const TRIAGE_QUESTION_OPTIONS = ["対象を cancelled にする", "保留する"];

export function createTriageRuntime(deps: {
  repository: TriageRepository;
  bindings(): Promise<readonly ActioBinding[]>;
  client: Pick<ActioWorkflowClient, "listForTriage" | "cancelTriagedTask" | "recordConfirmation">;
  canRun(): boolean;
  now(): number;
  warn(message: string): void;
}) {
  let scanning: Promise<void> | null = null;
  let applying: Promise<void> | null = null;
  let checking: Promise<void> | null = null;
  const activeConfirmations = new Set<string>();
  let stopped = false;
  const bindings = async () => (await deps.bindings()).filter(binding => binding.subsidiaryId === null);
  const day = () => jstMinute(new Date(deps.now())).slice(0, 10);
  const ownsWork = () => !stopped && deps.canRun();
  async function run(): Promise<string | null> {
    if (stopped || !deps.canRun()) return null;
    const now = deps.now();
    const date = jstMinute(new Date(now)).slice(0, 10);
    if (!scanning && await deps.repository.reserve(date, now)) {
      scanning = scanTriage({ date, now, bindings, list: (binding, signal) => deps.client.listForTriage(binding, signal) })
        .then(({ report, proposals, confirmations }) => deps.repository.save(report, proposals, confirmations))
        .catch(() => deps.warn("Actio 棚卸しの保存を確認できませんでした。"))
        .finally(() => { scanning = null; });
    }
    return date;
  }

  async function checksheet(date?: string) {
    if (!ownsWork()) return null;
    const saved = await deps.repository.checksheetDay(date);
    if (!saved) return null;
    return { ...saved, status: saved.ready ? "ready" : scanning ? "scanning" : "interrupted",
      pageSize: CONFIRMATION_PAGE_SIZE, projects: await deps.repository.confirmations.projects(saved.date, activeConfirmations) };
  }

  function processConfirmations(): Promise<void> | null {
    if (!ownsWork()) return null;
    checking ??= applyConfirmations({
      repository: deps.repository.confirmations, bindings, client: deps.client, ownsWork, active: activeConfirmations,
    })
      .finally(() => { checking = null; });
    return checking;
  }

  async function apply({ plan, actor, results }: StoredProposal): Promise<void> {
    if (!actor || !(await deps.repository.claimApplication(plan.id))) return;
    const targets = await withinTriageBudget(bindings).catch(() => [] as readonly ActioBinding[]);
    const matches = targets.filter(binding => triageBindingKey(binding) === plan.bindingKey);
    const binding = matches.length === 1 ? matches[0] : undefined;
    const marker = `Concordia 棚卸し ${plan.date} / ${plan.id} (Discord 承認者 ${actor})`;
    for (const item of plan.items) {
      if (stopped || !deps.canRun()) return;
      const result = binding && await deps.repository.claimWrite(plan.bindingKey, item.task)
        ? await withActingFor({ platform: "discord", userId: actor },
          () => deps.client.cancelTriagedTask(binding, item, marker)).catch(() => "unknown" as const)
        : "unknown";
      if (result === "changed") await deps.repository.releaseUnchangedWrite(plan.bindingKey, item.task);
      results[item.task.id] = result;
      await deps.repository.recordResults(plan.id, results, false);
    }
    await deps.repository.recordResults(plan.id, results, true);
  }

  function processApprovals(): Promise<void> | null {
    if (stopped || !deps.canRun()) return null;
    if (applying) return applying;
    applying = (async () => {
      for (const proposal of await deps.repository.approved()) {
        if (stopped || !deps.canRun()) break;
        await apply(proposal);
      }
    })().finally(() => { applying = null; });
    return applying;
  }

  async function read(date?: string) {
    if (!deps.canRun()) return null;
    const saved = await deps.repository.day(date);
    if (!saved) return null;
    const proposals = (await deps.repository.proposals(saved.date)).map(({ plan, decision, results, cardClaimed, resultClaimed }) => {
      const outcomes = Object.values(results);
      return {
        id: plan.id, project: plan.project, label: plan.label, decision, cardClaimed, resultClaimed,
        interrupted: decision === "applying" && !applying,
        items: plan.items.map(({ task, keep, reason }) => ({
          task: task.id, title: task.title, keep: keep?.id, reason,
          outcome: Object.hasOwn(results, task.id) ? results[task.id] : null,
        })),
        cancelled: outcomes.filter(outcome => outcome === "cancelled").length,
        changed: outcomes.filter(outcome => outcome === "changed").length,
        unknown: outcomes.filter(outcome => outcome === "unknown").length
          + (decision === "applying" && !applying ? plan.items.length - outcomes.length : 0),
      };
    });
    return { ...saved, status: saved.report ? "ready" : scanning ? "scanning" : "interrupted",
      delivery: saved.delivery === "sending" ? "unconfirmed" : saved.delivery,
      summary: saved.report ? summarizeTriage(saved.report) : null, proposals };
  }

  return {
    day, read, run, checksheet,
    async confirmationPage(date: string, project: number, page: number) {
      return ownsWork() ? await deps.repository.confirmations.page(date, project, page, activeConfirmations) : null;
    },
    async submitConfirmations(date: string, project: number, selections: readonly ConfirmationSelection[], actor: string) {
      if (!ownsWork()) return null;
      return await deps.repository.confirmations.submit(date, project, selections, actor, deps.now());
    },
    start() {
      const scheduler = startSupervisedInterval("actio-triage", async () => {
        if (jstMinute(new Date(deps.now())).slice(11) >= "08:00") await run();
        await processApprovals();
      }, { intervalMs: 30_000, initialDelayMs: 5_000, log: { warn: deps.warn } });
      const reviewWorker = startSupervisedInterval("actio-checksheet", () => processConfirmations(), {
        intervalMs: 3_000, initialDelayMs: 3_000, log: { warn: deps.warn },
      });
      return async () => {
        stopped = true;
        scheduler.stop();
        reviewWorker.stop();
        await Promise.allSettled([applying, scanning, checking]);
      };
    },
  };
}

export type TriageRuntime = ReturnType<typeof createTriageRuntime>;
