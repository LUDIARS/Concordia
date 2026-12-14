import { createHash, randomUUID } from "node:crypto";
import { setTimeout as delay } from "node:timers/promises";
import type { BuildInput, BuildJob, MergeReturnBuildInput, SpawnInput } from "./models.js";
import { isMergeCommit, mergeReturnKey } from "./merge-return-policy.js";
import { buildIdentity, receiptMatch } from "./policy.js";
import type { DbQueryable } from "../db/port/types.js";
import type { ConfluxRepository } from "./repository.js";
import type { SessionReceipt } from "./models.js";
import type { SpawnLaunchOutcome } from "./spawn-ledger.js";

export type ConfluxError = { status: 400 | 403 | 404 | 409 | 503; error: string };
type SpawnOutcome = SessionReceipt | ConfluxError;

function fingerprint(value: unknown): string {
  const canonical = JSON.stringify(value, (_key, item: unknown) => {
    if (!item || typeof item !== "object" || Array.isArray(item)) return item;
    return Object.fromEntries(Object.entries(item).sort(([a], [b]) => a < b ? -1 : a > b ? 1 : 0));
  });
  return createHash("sha256").update(canonical).digest("hex");
}

const pending = { status: 503, error: "spawn_result_unavailable" } as const;

export class ConfluxRequests {
  constructor(private readonly repo: Pick<ConfluxRepository, "spawn" | "reserveSpawn" | "finishLaunch" | "reconcileSpawn" | "queueBuild">, private readonly deps: {
    canSpawn: (input: SpawnInput) => Promise<ConfluxError | null>;
    launch: (input: SpawnInput, enrollment: string) => Promise<boolean>;
    canBuild: (project: string) => boolean;
    now?: () => number;
    spawnWaitMs?: number;
    /** 起動の結果を Cc の変更列に積む (CC-CF-INV-05)。 失敗しても起動の応答は変えない。 */
    onLaunched?: (input: SpawnInput, outcome: SpawnLaunchOutcome) => Promise<void> | void;
  }) {}

  private async report(input: SpawnInput, outcome: SpawnLaunchOutcome): Promise<void> {
    try {
      await this.deps.onLaunched?.(input, outcome);
    } catch {
      // 記録の失敗は受付の結果に伝播させない (CC-CF-INV-04 と同じ扱い)。
    }
  }

  async lookup(key: string): Promise<SpawnOutcome> {
    const entry = await this.repo.spawn(key);
    if (!entry) return { status: 404, error: "spawn_not_found" };
    const session = await this.repo.reconcileSpawn(entry);
    if (session) return { accepted: true, session_id: session.id, run_id: entry.run_id, status: session.status };
    return entry.state === "failed" ? { status: 409, error: "spawn_failed" } : pending;
  }

  async spawn(input: SpawnInput): Promise<SpawnOutcome> {
    const key = input.idempotency_key;
    const digest = fingerprint(input);
    const match = receiptMatch((await this.repo.spawn(key))?.fingerprint, digest);
    if (match === "conflict") return { status: 409, error: "idempotency_conflict" };
    if (match === "same") return this.lookup(key);
    const rejection = await this.deps.canSpawn(input);
    if (rejection) return rejection;
    const enrollment = randomUUID();
    if (!await this.repo.reserveSpawn(key, digest, randomUUID(), enrollment)) {
      return receiptMatch((await this.repo.spawn(key))?.fingerprint, digest) === "same"
        ? await this.lookup(key) : { status: 409, error: "idempotency_conflict" };
    }
    try {
      if (!await this.deps.launch(input, enrollment)) {
        await this.repo.finishLaunch(key, "failed");
        await this.report(input, "failed");
        return await this.lookup(key);
      }
    } catch {
      // A thrown launcher error does not prove the process was never started.
      await this.repo.finishLaunch(key, "uncertain");
      await this.report(input, "uncertain");
      return this.lookup(key);
    }
    await this.report(input, "started");
    const until = Date.now() + (this.deps.spawnWaitMs ?? 5_000);
    let result = await this.lookup(key);
    while (result === pending && Date.now() < until) {
      await delay(100);
      result = await this.lookup(key);
    }
    return result;
  }

  async build(input: BuildInput): Promise<{ accepted: true } | ConfluxError> {
    const identity = buildIdentity(input.dedupe_key, input.commit);
    const branch = `evolution/${input.tide}/${input.variant}`;
    if (!identity || (input.branch && input.branch !== branch && input.branch !== `${branch}/main`)) {
      return { status: 400, error: "invalid_build_target" };
    }
    return this.queueBuild({ ...input, ...identity }, input);
  }

  /** db: merge return の受付と同じトランザクションに載せるときに渡す。 */
  async buildForMerge(input: MergeReturnBuildInput, db?: DbQueryable): Promise<{ accepted: true } | ConfluxError> {
    if (!isMergeCommit(input.merge_commit_sha) || input.dedupe_key !== mergeReturnKey(input)
      || !input.branch || input.branch.length > 200) return { status: 400, error: "invalid_build_target" };
    return this.queueBuild({ ...input, commit: input.merge_commit_sha, merge_return: true }, input, db);
  }

  private async queueBuild(job: BuildJob, input: BuildInput | MergeReturnBuildInput, db?: DbQueryable): Promise<{ accepted: true } | ConfluxError> {
    if (!this.deps.canBuild(job.project_code)) return { status: 403, error: "build_not_enabled" };
    const digest = fingerprint({ ...input, platforms: [...new Set(input.platforms)].sort() });
    const stored = await this.repo.queueBuild(job, digest, (this.deps.now ?? Date.now)(), db);
    return receiptMatch(stored, digest) === "same" ? { accepted: true } : { status: 409, error: "dedupe_conflict" };
  }
}
