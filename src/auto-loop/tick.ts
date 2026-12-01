import { randomUUID } from "node:crypto";
import { actioTaskRevision } from "../taskflow/actio-task-revision.js";
import { canReserve, inspectionAction, orderCandidates, type Candidate, type Inspection } from "./policy.js";
import type { AutoLoopRepository, LoopTask } from "./repository.js";
import { resumeAfterAnswer } from "./human-gate.js";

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
  createQuestion(task: Candidate, requestId: string, details: string, approval: boolean): number;
  answer(row: LoopTask): { text: string; index: number | null } | null;
  invoke(task: Candidate, runId: string, humanAnswer: string | undefined, expectedRevision: string): Promise<{ ok: boolean; error?: string }>;
  runOutcome(runId: string): { phase: "delegated" | "pr_submitted" | "completed" | "failed"; detail: string } | null;
  capacity(): { limit: number; globalLimit: number; globalUsed: number };
  now(): number;
  warn(context: string, error: unknown): void;
}

export class AutoLoopTick {
  constructor(private readonly ports: TickPorts) {}

  async run(ownsWork: () => boolean): Promise<void> {
    this.reconcile();
    const { repository } = this.ports;
    const enabled = repository.enabled();
    const categories = repository.enabledCategories();
    if (!ownsWork() || (enabled.size === 0 && categories.size === 0)) return;
    repository.registerDay(this.ports.now());
    if (!this.hasCapacity()) return;
    const projects = categories.size === 0 ? [...enabled] : await this.ports.linkedProjects();
    if (!ownsWork()) return;
    const pages = await Promise.all(projects.map(async (code) => {
      try { return await this.ports.list(code); }
      catch (error) { this.ports.warn(`Actio list ${code}`, error); return []; }
    }));
    for (const candidate of orderCandidates(pages.flat(), enabled, categories)) {
      if (!ownsWork() || !this.hasCapacity()) return;
      if (!repository.isTarget(candidate)) continue;
      try { await this.handle(candidate, ownsWork); }
      catch (error) { this.ports.warn(`task ${candidate.reference}`, error); }
    }
  }

  private hasCapacity(): boolean {
    const { limit, globalLimit, globalUsed } = this.ports.capacity();
    return canReserve(limit, this.ports.repository.tasks("reserved", "delegated", "pr_submitted").length, globalLimit, globalUsed);
  }

  private reconcile(): void {
    const { repository, now } = this.ports;
    for (const row of repository.tasks("reserved", "delegated", "pr_submitted")) {
      const outcome = this.ports.runOutcome(row.runId!);
      if (outcome && outcome.phase !== row.phase && !(row.phase === "pr_submitted" && outcome.phase === "delegated")) {
        repository.advance(row, outcome.phase, outcome.detail, now());
      }
      else if (!outcome && row.phase === "reserved") {
        repository.advance(row, "failed", "委託台帳に受付の確証がありません。Actio と照合してください。", now());
      }
    }
    for (const row of repository.tasks("unclear", "approval")) {
      const answer = this.ports.answer(row);
      if (!answer || (row.phase !== "unclear" && row.phase !== "approval")) continue;
      const result = resumeAfterAnswer(row.phase, answer);
      repository.answer(row, result.phase, result.phase === "answered" ? result.text : row.detail);
    }
  }

  private async handle(candidate: Candidate, ownsWork: () => boolean): Promise<void> {
    const { repository, now } = this.ports;
    const row = repository.task(candidate.reference);
    if (row?.runId || row?.phase === "unclear" || row?.phase === "approval") return;
    let task = await this.ports.read(candidate);
    if (task.status !== "pending" || task.assigned || !ownsWork() || !repository.isTarget(task)) return;
    const version = actioTaskRevision(task.title, task.body, task.priority);
    const sameVersion = row?.version === version;
    if (sameVersion && (row?.phase === "implemented" || row?.phase === "declined")) return;
    const approved = sameVersion && row?.phase === "approved";
    const answer = sameVersion ? row?.clarification ?? undefined : undefined;
    const inspection = approved ? { kind: "ready" as const, heavy: true, reason: row!.detail }
      : await this.ports.inspect(task, answer);
    if (!ownsWork() || !repository.isTarget(task)) return;
    if (!repository.enabled().has(task.project) && !approved) {
      // A category may change in Actio while inspection is in flight.
      task = await this.ports.read(task);
      if (!ownsWork() || task.status !== "pending" || task.assigned || !repository.isTarget(task)
        || actioTaskRevision(task.title, task.body, task.priority) !== version) return;
    }
    const action = inspectionAction(task.priority, inspection, approved);
    if (inspection.kind === "implemented") {
      repository.record(task, version, "implemented", inspection.evidence.join("\n"), now());
      return;
    }
    if (action === "approval" || inspection.kind === "unclear") {
      const requestId = `${task.reference}:${version}:${(row?.attempt ?? 0) + 1}`;
      const detail = inspection.kind === "unclear" ? inspection.question : inspection.reason;
      const questionId = this.ports.createQuestion(task, requestId, detail, action === "approval");
      repository.record(task, version, action === "approval" ? "approval" : "unclear", detail, now(), questionId, answer);
      return;
    }
    const { limit, globalLimit, globalUsed } = this.ports.capacity();
    const runId = randomUUID();
    if (!repository.reserve(task, version, runId, limit, globalLimit, globalUsed)) return;
    const result = await this.ports.invoke(task, runId, answer, version);
    const reserved = repository.task(task.reference);
    if (!reserved) return;
    const outcome = this.ports.runOutcome(runId);
    if (outcome) repository.advance(reserved, outcome.phase, outcome.detail, now());
    else if (!result.ok) repository.advance(reserved, "failed", result.error ?? "委託を受け付けられませんでした。", now());
  }
}
