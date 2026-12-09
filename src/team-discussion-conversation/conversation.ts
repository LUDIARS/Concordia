// @spec チーム相談のファシリテーション
import { discussionCheckpoint, discussionIsQuiet, parseDiscussionDecision, type DiscussionReceipt } from "./policy.js";
import type { DiscussionCandidate, DiscussionFacilitationRepository, DiscussionScope } from "./repository.js";
import { markDiscussionImagesUnverified } from "./evidence-policy.js";
import { prepareEvaluationEvidence, type EvaluationEvidencePorts, type EvaluationImage } from "./evaluation-evidence.js";
import { discussionEvaluationPrompt } from "./evaluation-prompt.js";

export type DiscussionRunner = (prompt: string, options: {
  conversationOnly: true;
  recordPrompt: false;
  signal: AbortSignal;
  timeoutMs: number;
  images?: readonly EvaluationImage[];
}) => Promise<{ ok: boolean; stdout: string; imageInputUnavailable?: boolean }>;

export type DiscussionDeliver = (message: DiscussionScope & { through: string; delta: string; part: number; day?: string },
  signal: AbortSignal) => Promise<DiscussionReceipt | null>;

export class DiscussionDeliveryRejected extends Error {}
export class DiscussionDeliveryRetryable extends Error {}

export function discussionFacilitator(input: {
  repo: DiscussionFacilitationRepository;
  ownsTeam: (teamId: string) => boolean;
  historyReady: (teamId: string) => boolean;
  run: DiscussionRunner;
  evidence: EvaluationEvidencePorts;
  deliver: DiscussionDeliver;
  warn: (message: string) => void;
  now?: () => number;
}) {
  const { repo } = input;
  const abort = new AbortController();
  const retryAfter = new Map<string, number>();
  const now = input.now ?? Date.now;
  let active: Promise<void> | undefined;
  // 途中で止まった行の戻しは最初の tick の前に済ませる (口は非同期なので組み立ての中では待たない)。
  const recovered = repo.recover().catch(() => input.warn("team discussion facilitation recovery could not be saved"));

  async function evaluate(job: DiscussionCandidate): Promise<void> {
    if (!await repo.claim(job)) return;
    let result: Awaited<ReturnType<DiscussionRunner>> | undefined;
    try {
      const evidence = await prepareEvaluationEvidence(job, await repo.posts(job), input.evidence, abort.signal, input.ownsTeam);
      const options = { conversationOnly: true, recordPrompt: false, signal: abort.signal, timeoutMs: 90_000 } as const;
      result = await input.run(discussionEvaluationPrompt(job.currentSummary, evidence.posts),
        evidence.images.length ? { ...options, images: evidence.images } : options);
      if (evidence.images.length && result.imageInputUnavailable && !abort.signal.aborted && input.ownsTeam(job.teamId)) {
        result = await input.run(discussionEvaluationPrompt(job.currentSummary, markDiscussionImagesUnverified(evidence.posts)), options);
      }
    } catch {
      // The durable claim records this range even when the provider throws.
    }
    const decision = parseDiscussionDecision(result?.stdout ?? "", result?.ok === true
      && !abort.signal.aborted && input.ownsTeam(job.teamId));
    await repo.saveDecision(job, decision);
    if (!decision) input.warn(`team discussion evaluation failed for channel ${job.channelId}`);
  }

  async function deliver(job: DiscussionCandidate): Promise<void> {
    if (job.delta === null || job.proposedSummary === null) throw new Error("Ready discussion is missing its decision");
    const part = (JSON.parse(job.receiptIds) as string[]).length;
    if (!await repo.claimDelivery(job)) return;
    let receipt: DiscussionReceipt | null;
    try {
      const day = part === 0 || await repo.hasDailyRange(job) ? job.day.date : undefined;
      receipt = await input.deliver({ ...job, through: job.latestId, delta: job.delta, part, day }, abort.signal);
    } catch (error) {
      if (error instanceof DiscussionDeliveryRetryable) {
        await repo.saveDelivery(job, null, null, "ready");
        retryAfter.set(job.channelId, now() + 30_000);
        input.warn(`team discussion daily delivery will retry for channel ${job.channelId}`);
        return;
      }
      const state = error instanceof DiscussionDeliveryRejected && part === 0 && !await repo.hasDailyRange(job) ? "failed" : "unknown";
      await repo.saveDelivery(job, null, null, state);
      input.warn(`team discussion delivery ${state} for channel ${job.channelId}`);
      return;
    }
    const checkpoint = discussionCheckpoint(job.latestId, job.proposedSummary, receipt);
    await repo.saveDelivery(job, receipt, checkpoint, checkpoint ? "done" : "ready");
  }

  async function processNext(): Promise<void> {
    await recovered;
    const at = now();
    const job = (await repo.candidates()).find(candidate => input.ownsTeam(candidate.teamId) && input.historyReady(candidate.teamId)
      && (candidate.state === "ready" ? (retryAfter.get(candidate.channelId) ?? 0) <= at : discussionIsQuiet(candidate.lastPostAt, at)));
    if (!job) return;
    retryAfter.delete(job.channelId);
    if (job.state === "ready") await deliver(job);
    else await evaluate(job);
  }

  return {
    tick(): Promise<void> {
      if (abort.signal.aborted) return Promise.resolve();
      active ??= processNext().catch(() => input.warn("team discussion facilitation work could not be saved"))
        .finally(() => { active = undefined; });
      return active;
    },
    async stop(): Promise<void> {
      abort.abort();
      await active;
    },
  };
}
