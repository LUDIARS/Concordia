import type { AppendTaskNote } from "./stampede-confirmation.js";
import { stalledReason, type StallBlocker } from "./stampede-stall-policy.js";
import type { AutoLoopRepository, LoopTask } from "./repository.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface CutoffObservation {
  sessionId: string;
  blocker: StallBlocker;
  progressAt: number;
  fingerprint: string;
  summary: string;
}

export interface StampedeCutoffPorts {
  repository: AutoLoopRepository;
  observe(row: LoopTask): Promise<CutoffObservation | null>;
  stopState(row: LoopTask): Promise<"active" | "pending" | "stopped" | "unknown">;
  stop(row: LoopTask): Promise<void>;
  appendNote: AppendTaskNote;
  now(): number;
  warn(context: string, error: unknown): void;
}

export class StampedeCutoff {
  constructor(private readonly ports: StampedeCutoffPorts) {}

  async reconcile(ownsWork: () => boolean, ownsStampede: () => Awaitable<boolean>): Promise<void> {
    const { repository, warn } = this.ports;
    const rows = [...await repository.tasks("stopping"), ...(await ownsStampede() ? await repository.tasks("delegated", "pr_submitted") : [])];
    await Promise.all(rows.map(async row => {
      try { await this.reconcileOne(row, ownsWork, ownsStampede); }
      catch (error) { warn(`stampede cutoff ${row.reference}`, error); }
    }));
  }

  private async reconcileOne(row: LoopTask, ownsWork: () => boolean, ownsStampede: () => Awaitable<boolean>): Promise<void> {
    const { repository, stopState, stop, appendNote, now } = this.ports;
    if (!ownsWork() || !row.runId) return;
    const state = await stopState(row);
    if (row.phase === "stopping" && state === "stopped") {
      const note = `### スタンピードの停滞による打ち切り（run ${row.runId}）\n\n${row.detail}`;
      if (await appendNote(row, note, ownsWork) !== null && ownsWork()) {
        await repository.advance(row, "timed_out", row.detail, now());
      }
      return;
    }
    if (state !== "active") return;
    if (!await ownsStampede()) {
      await repository.observeStall(row.runId, null, now());
      if (row.phase === "stopping") await repository.advance(row, "delegated", "打ち切り要求の前にモードを解除しました。", now());
      return;
    }
    const observation = await this.ports.observe(row);
    if (!await ownsStampede() || await stopState(row) !== "active") return;
    const sampledAt = now();
    const changedAt = await repository.observeStall(row.runId, observation?.fingerprint ?? null, sampledAt);
    const reason = observation && stalledReason(sampledAt, Math.max(changedAt, observation.progressAt), observation.blocker);
    if (!reason) {
      if (row.phase === "stopping") await repository.advance(row, "delegated", "進捗を確認したため打ち切りを取り消しました。", now());
      return;
    }
    const detail = `日時 ${new Date(sampledAt).toISOString()}\n理由 ${reason}のまま進捗なし\n${observation.summary}`;
    if (row.phase !== "stopping" && !await repository.advance(row, "stopping", detail, sampledAt, observation.sessionId)) return;
    await stop({ ...row, stopSessionId: observation.sessionId });
  }
}
