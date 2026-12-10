import { randomUUID } from "node:crypto";
import { actioTaskRevision } from "../taskflow/actio-task-revision.js";
import { isHumanConfirmation } from "../taskflow/human-confirmation.js";
import { canReserve, inspectionAction, orderCandidates, type Candidate, type Inspection } from "./policy.js";
import type { AutoLoopRepository, LoopTask } from "./repository.js";
import { orderStampedeCandidates } from "./stampede-policy.js";
import type { StampedeConfirmation } from "./stampede-confirmation.js";
import type { StampedeCutoff } from "./stampede-cutoff.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface TaskForInspection extends Candidate {
  body: string;
  assigned: boolean;
}

interface TickPorts {
  repository: AutoLoopRepository;
  linkedProjects(): Promise<readonly string[]>;
  list(project: string): Promise<Candidate[]>;
  read(candidate: Candidate): Promise<TaskForInspection>;
  inspect(task: TaskForInspection, answer: string | undefined): Promise<Inspection>;
  createQuestion(task: Candidate, requestId: string, details: string): Promise<number>;
  answer(row: LoopTask): Promise<string | null>;
  invoke(task: Candidate, runId: string, humanAnswer: string | undefined, expectedRevision: string): Promise<{ ok: boolean; error?: string }>;
  runOutcome(runId: string): RunOutcome | null | Promise<RunOutcome | null>;
  capacity(): LoopCapacity | Promise<LoopCapacity>;
  maintainRegressions?(ownsWork: () => boolean): Promise<void>;
  now(): number;
  warn(context: string, error: unknown): void;
  confirmation: Pick<StampedeConfirmation, "reconcile" | "inspectAhead" | "canDispatch">;
  cutoff: Pick<StampedeCutoff, "reconcile">;
}

export interface RunOutcome { phase: "delegated" | "pr_submitted" | "completed" | "failed"; detail: string }
export interface LoopCapacity { limit: number; globalLimit: number; globalUsed: number }

export class AutoLoopTick {
  constructor(private readonly ports: TickPorts) {}

  async run(ownsWork: () => boolean): Promise<void> {
    const { repository } = this.ports;
    if (!ownsWork()) return;
    const ownsStampede = async () => ownsWork() && await repository.stampede();
    await this.ports.cutoff.reconcile(ownsWork, ownsStampede);
    if (!ownsWork()) return;
    await this.reconcile();
    await this.ports.confirmation.reconcile(ownsWork);
    if (!ownsWork()) return;
    await this.ports.maintainRegressions?.(ownsWork);
    const enabled = await repository.enabled();
    const categories = await repository.enabledCategories();
    const stampede = await repository.stampede();
    if (!ownsWork() || (!stampede && enabled.size === 0 && categories.size === 0)) return;
    await repository.registerDay(this.ports.now());
    if (!stampede && !(await this.hasCapacity())) return;
    const projects = !stampede && categories.size === 0 ? [...enabled] : await this.ports.linkedProjects();
    if (!ownsWork()) return;
    const pages = await Promise.all(projects.map(async (code) => {
      try { return await this.ports.list(code); }
      catch (error) { this.ports.warn(`Actio list ${code}`, error); return []; }
    }));
    const ordered = stampede ? orderStampedeCandidates(pages.flat()) : orderCandidates(pages.flat(), enabled, categories);
    if (stampede) await this.ports.confirmation.inspectAhead(ordered, ownsStampede);
    for (const candidate of ordered) {
      if (!ownsWork() || stampede !== await repository.stampede() || !(await this.hasCapacity())) return;
      if (!await repository.isTarget(candidate)) continue;
      try { await this.handle(candidate, async () => ownsWork() && stampede === await repository.stampede(), stampede); }
      catch (error) { this.ports.warn(`task ${candidate.reference}`, error); }
    }
  }

  private async hasCapacity(): Promise<boolean> {
    const { limit, globalLimit, globalUsed } = await this.ports.capacity();
    return canReserve(limit, await this.ports.repository.regressions.slotsUsed(), globalLimit, globalUsed);
  }

  private async reconcile(): Promise<void> {
    const { repository, now } = this.ports;
    for (const row of await repository.tasks("reserved", "delegated", "pr_submitted")) {
      const outcome = await this.ports.runOutcome(row.runId!);
      if (outcome && outcome.phase !== row.phase && !(row.phase === "pr_submitted" && outcome.phase === "delegated")) {
        await repository.advance(row, outcome.phase, outcome.detail, now());
      }
      else if (!outcome && row.phase === "reserved") {
        await repository.advance(row, "failed", "委託台帳に受付の確証がありません。Actio と照合してください。", now());
      }
    }
    for (const row of await repository.tasks("unclear")) {
      const answer = await this.ports.answer(row);
      if (answer) await repository.answer(row, answer);
    }
  }

  private async handle(candidate: Candidate, ownsWork: () => Awaitable<boolean>, stampede: boolean): Promise<void> {
    const { repository, now } = this.ports;
    const row = await repository.task(candidate.reference);
    if (row?.runId || row?.phase === "unclear" || row?.phase === "preconfirm"
      || row?.phase === "preflight_needed" || (stampede && !row)) return;
    let task = await this.ports.read(candidate);
    if (task.status !== "pending" || task.assigned || isHumanConfirmation(task.title) || !await ownsWork() || !await repository.isTarget(task)) return;
    const version = actioTaskRevision(task.title, task.body, task.priority);
    const previous = row?.version === version ? row : undefined;
    if (previous?.phase === "implemented" || previous?.phase === "declined") return;
    if (stampede && !await this.ports.confirmation.canDispatch(task)) return;
    if (!await ownsWork()) return;
    const answer = previous?.clarification ?? undefined;
    // Legacy approval rows already passed inspection for this Actio revision.
    const inspection = previous?.phase === "approval" || previous?.phase === "approved"
      ? { kind: "ready" as const, heavy: true, reason: previous.detail }
      : await this.ports.inspect(task, answer);
    if (!await ownsWork() || !await repository.isTarget(task)) return;
    if (!await repository.stampede() && !(await repository.enabled()).has(task.project)) {
      // A category may change in Actio while inspection is in flight.
      task = await this.ports.read(task);
      if (!await ownsWork() || task.status !== "pending" || task.assigned || isHumanConfirmation(task.title) || !await repository.isTarget(task)
        || actioTaskRevision(task.title, task.body, task.priority) !== version) return;
    }
    if (inspectionAction(inspection) !== "dispatch") {
      if (inspection.kind === "implemented") {
        await repository.record(task, version, "implemented", inspection.evidence.join("\n"), now());
      } else if (inspection.kind === "unclear") {
        const requestId = `${task.reference}:${version}:${(row?.attempt ?? 0) + 1}`;
        const questionId = await this.ports.createQuestion(task, requestId, inspection.question);
        await repository.record(task, version, "unclear", inspection.question, now(), questionId, answer);
      }
      return;
    }
    const { limit, globalLimit, globalUsed } = await this.ports.capacity();
    const runId = randomUUID();
    if (!await repository.reserve(task, version, runId, limit, globalLimit, globalUsed)) return;
    const result = await this.ports.invoke(task, runId, answer, version);
    const reserved = await repository.task(task.reference);
    if (!reserved) return;
    const outcome = await this.ports.runOutcome(runId);
    if (outcome) await repository.advance(reserved, outcome.phase, outcome.detail, now());
    else if (!result.ok) await repository.advance(reserved, "failed", result.error ?? "委託を受け付けられませんでした。", now());
  }
}
