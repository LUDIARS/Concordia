import type { InstructionAgent } from "../agent-instructions/instruction-policy.js";
import type { InstructionService } from "../agent-instructions/instruction-service.js";
import { mergeReturnInstruction } from "./merge-return-instruction.js";
import { decideMergeReturn, mergeReturnKey, type MergeReturnTarget } from "./merge-return-policy.js";
import { MergeReturnRepository, type MergeReturnStatus } from "./merge-return-repository.js";
import type { ConfluxRequests } from "./requests.js";

export interface MergeReturnConfig {
  platforms: string[];
  agent: InstructionAgent;
  /** false: the agent builds the commit itself and no Conflux build is queued. */
  build: boolean;
}

export class MergeReturnService {
  constructor(private readonly deps: {
    settings: (project: string) => MergeReturnConfig | undefined;
    breaker: () => { status: "OPEN" | "CLOSED"; reason: string | null };
    requests: Pick<ConfluxRequests, "buildForMerge">;
    /** 受付の記録・build の予約・指令の登録を 1 つのトランザクションで行う (どれかだけ残さない)。 */
    instructions: Pick<InstructionService, "registerInTransaction">;
    now?: () => number;
  }) {}

  async observe(observationKey: string, target: MergeReturnTarget, repository?: string): Promise<MergeReturnStatus | null> {
    const settings = this.deps.settings(target.project_code);
    // 遮断器は DB を読む (冷却が済んでいれば閉じ直す) ので、 トランザクションの外で先に読む。
    const breakerNow = settings ? this.deps.breaker() : null;
    return this.deps.instructions.registerInTransaction(async (tx, register) => {
      const repo = new MergeReturnRepository(tx);
      if (await repo.find(observationKey)) return null;
      const alreadyQueued = await repo.wasQueued(target);
      const breaker = !alreadyQueued && breakerNow ? breakerNow : { status: "CLOSED" as const, reason: null };
      const decision = decideMergeReturn(alreadyQueued, Boolean(settings), breaker);
      const base = {
        ...target, observation_key: observationKey, observed_at: (this.deps.now ?? Date.now)(),
        build_key: null, instruction_id: null,
      };
      if (decision !== "queued" || !settings) {
        await repo.insert({ ...base, status: decision, reason: decision === "breaker_open" ? breaker.reason : null });
        return decision;
      }

      const dedupeKey = mergeReturnKey(target);
      if (settings.build) {
        const build = await this.deps.requests.buildForMerge({ ...target, dedupe_key: dedupeKey, platforms: settings.platforms }, tx);
        if ("error" in build) {
          await repo.insert({ ...base, status: "build_rejected", reason: build.error });
          return "build_rejected";
        }
      }
      const instruction = await register({
        agent: settings.agent,
        type: "playtest",
        ...mergeReturnInstruction(target, dedupeKey, settings.build, repository ?? null, settings.agent),
      });
      // build_key stays null for agent builds; the control API reads that as build_mode "agent".
      await repo.insert({
        ...base, status: "queued", reason: null, build_key: settings.build ? dedupeKey : null, instruction_id: instruction.id,
      });
      return "queued";
    });
  }
}
