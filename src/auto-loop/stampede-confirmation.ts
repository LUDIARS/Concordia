import type { Awaitable } from "../shared/awaitable.js";
import { redactSecrets } from "../shared/redact-secrets.js";
import { isHumanConfirmation } from "../taskflow/human-confirmation.js";
import type { Candidate } from "./policy.js";
import type { AutoLoopRepository, LoopTask } from "./repository.js";
import { STAMPEDE_QUESTION_LIMIT, stampedePreflight } from "./stampede-policy.js";
import { actioTaskRevision } from "../taskflow/actio-task-revision.js";
import type { TaskForInspection } from "./tick.js";

export type AppendTaskNote = (task: Pick<Candidate, "project" | "reference">, note: string,
  ownsWork: () => boolean, expectedRevision?: string) => Promise<string | null>;

export interface StampedeConfirmationPorts {
  repository: AutoLoopRepository;
  read(candidate: Candidate): Promise<TaskForInspection>;
  inspect(task: TaskForInspection): Promise<string | null>;
  createQuestion(task: Candidate, requestId: string, details: string): Promise<number>;
  decision(row: LoopTask): Promise<{ text: string; at: number } | null>;
  appendNote: AppendTaskNote;
  now(): number;
  warn(context: string, error: unknown): void;
}

export class StampedeConfirmation {
  constructor(private readonly ports: StampedeConfirmationPorts) {}

  async reconcile(ownsWork: () => boolean): Promise<void> {
    const { repository, decision, appendNote, now, warn } = this.ports;
    for (const row of await repository.tasks("preconfirm")) {
      if (!ownsWork()) return;
      const answer = await decision(row);
      if (!answer) continue;
      try {
        const text = redactSecrets(answer.text);
        const note = `### 人間の判断（${new Date(answer.at).toISOString()} / 質問 ${row.questionId}）\n\n`
          + text.split(/\r?\n/).map(line => `> ${line}`).join("\n");
        const version = await appendNote(row, note, ownsWork, row.version);
        if (ownsWork()) await repository.resolvePreconfirmation(row, version, text, text.trim() === "見送り", now());
      } catch (error) { warn(`stampede decision ${row.reference}`, error); }
    }
  }

  async inspectAhead(ordered: readonly Candidate[], ownsStampede: () => Awaitable<boolean>): Promise<void> {
    const { repository, read, warn } = this.ports;
    if (!await ownsStampede()) return;
    const questionFull = (await repository.tasks("preconfirm")).length >= STAMPEDE_QUESTION_LIMIT;
    const rows = await Promise.all(ordered.map(task => repository.task(task.reference)));
    const candidates = ordered.filter((_task, index) => {
      const row = rows[index];
      return !row?.runId && row?.phase !== "preconfirm" && row?.phase !== "unclear"
        && !(row?.version && ["preflight_ready", "preflight_confirmed", "implemented", "declined"].includes(row.phase))
        && !(questionFull && row?.phase === "preflight_needed");
    });
    const pending = await Promise.allSettled(stampedePreflight(candidates).map(async candidate => {
      const task = await read(candidate);
      return { task, result: await this.evaluate(task, ownsStampede) };
    }));
    for (const item of pending) {
      if (!await ownsStampede()) return;
      if (item.status === "rejected") { warn("stampede preflight", item.reason); continue; }
      const { task, result } = item.value;
      if (result) {
        try { await this.record(task, result); }
        catch (error) { warn(`stampede preflight ${task.reference}`, error); }
      }
    }
  }

  async canDispatch(task: TaskForInspection): Promise<boolean> {
    const row = await this.ports.repository.task(task.reference);
    if (!row || !["preflight_ready", "preflight_confirmed", "implemented", "declined"].includes(row.phase)) return false;
    if (row.version !== actioTaskRevision(task.title, task.body, task.priority)) {
      if (row.version) await this.ports.repository.invalidatePreflight(row);
      return false;
    }
    return row.phase === "preflight_ready" || row.phase === "preflight_confirmed";
  }

  private async evaluate(task: TaskForInspection, ownsStampede: () => Awaitable<boolean>) {
    const { repository, inspect } = this.ports;
    if (!await ownsStampede() || task.status !== "pending" || task.assigned || isHumanConfirmation(task.title)) return null;
    const row = await repository.task(task.reference);
    if (row?.runId || row?.phase === "preconfirm" || row?.phase === "unclear") return null;
    const version = actioTaskRevision(task.title, task.body, task.priority);
    const previous = row?.version === version ? row : undefined;
    if (previous && ["preflight_ready", "preflight_confirmed", "implemented", "declined"].includes(previous.phase)) return null;
    const question = previous?.phase === "preflight_needed" ? previous.detail : await inspect(task);
    return { version, previous, question };
  }

  private async record(task: TaskForInspection, result: { version: string; previous: LoopTask | undefined; question: string | null }): Promise<void> {
    const { repository, createQuestion, now } = this.ports;
    const { version, previous, question } = result;
    if (question === null) {
      await repository.record(task, version, "preflight_ready", "", now(), null, previous?.clarification);
      return;
    }
    if ((await repository.tasks("preconfirm")).length >= STAMPEDE_QUESTION_LIMIT) {
      if (!previous || previous.phase !== "preflight_needed") await repository.record(task, version, "preflight_needed", question, now());
      return;
    }
    const row = await repository.task(task.reference);
    const requestId = `stampede:${task.reference}:${version}:${(row?.attempt ?? 0) + 1}`;
    const id = await createQuestion(task, requestId, `${question}\n今回は着手を保留する場合は「見送り」と回答してください。`);
    await repository.record(task, version, "preconfirm", question, now(), id);
  }
}
