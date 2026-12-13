import type { InstructionAgent } from "../agent-instructions/instruction-policy.js";
import type { InstructionService } from "../agent-instructions/instruction-service.js";
import type { DbQueryable } from "../db/port/types.js";
import { mergeReturnInstruction } from "./merge-return-instruction.js";
import { decideMergeReturn, mergeReturnKey, type MergeReturnTarget } from "./merge-return-policy.js";
import { MergeReturnRepository, type MergeReturnRecord, type MergeReturnStatus } from "./merge-return-repository.js";
import type { ConfluxRequests } from "./requests.js";

/**
 * 再試遊の担い手。 指令ブリッジの agent (muse / dots) には指令を出す。 `ingenium` は指令を出さず、
 * Gen5 の送り手が設定の replay をローカルで起動する (CC-RET-INV-08、 spec/feature/gen5-flow-driver.md)。
 */
export type MergeReturnAgent = InstructionAgent | "ingenium";
export const LOCAL_REPLAY_AGENT = "ingenium";

export interface MergeReturnConfig {
  platforms: string[];
  agent: MergeReturnAgent;
  /** false: the agent builds the commit itself and no Conflux build is queued. */
  build: boolean;
}

export class MergeReturnService {
  constructor(private readonly deps: {
    settings: (project: string) => MergeReturnConfig | undefined;
    /** 遮断器の状態。 受付と同じトランザクションの口 (tx) で読む。 */
    breaker: (tx: DbQueryable) => Promise<{ status: "OPEN" | "CLOSED"; reason: string | null }>;
    requests: Pick<ConfluxRequests, "buildForMerge">;
    /** 受付の記録・build の予約・指令の登録を 1 つのトランザクションで行う (どれかだけ残さない)。 */
    instructions: Pick<InstructionService, "registerInTransaction">;
    now?: () => number;
    /** 台帳に記録が入った (保存が確定した後)。 Gen5 の段階の判定と再試遊の起動に使う。 */
    onRecorded?: (record: MergeReturnRecord) => void;
  }) {}

  async observe(observationKey: string, target: MergeReturnTarget, repository?: string): Promise<MergeReturnStatus | null> {
    let recorded: MergeReturnRecord | null = null;
    const status = await this.deps.instructions.registerInTransaction(async (tx, register): Promise<MergeReturnStatus | null> => {
      const repo = new MergeReturnRepository(tx);
      if (await repo.find(observationKey)) return null;
      const settings = this.deps.settings(target.project_code);
      const alreadyQueued = await repo.wasQueued(target);
      const breaker = !alreadyQueued && settings ? await this.deps.breaker(tx) : { status: "CLOSED" as const, reason: null };
      const decision = decideMergeReturn(alreadyQueued, Boolean(settings), breaker);
      const base = {
        ...target, observation_key: observationKey, observed_at: (this.deps.now ?? Date.now)(),
        build_key: null, instruction_id: null,
      };
      if (decision !== "queued" || !settings) {
        recorded = { ...base, status: decision, reason: decision === "breaker_open" ? breaker.reason : null };
        await repo.insert(recorded);
        return decision;
      }

      const dedupeKey = mergeReturnKey(target);
      if (settings.build) {
        const build = await this.deps.requests.buildForMerge({ ...target, dedupe_key: dedupeKey, platforms: settings.platforms }, tx);
        if ("error" in build) {
          recorded = { ...base, status: "build_rejected", reason: build.error };
          await repo.insert(recorded);
          return "build_rejected";
        }
      }
      const agent = settings.agent;
      // ingenium: 指令を出さない。 再試遊は Gen5 の送り手が受付の記録を見てローカルで起動する。
      const instruction = agent === LOCAL_REPLAY_AGENT ? null : await register({
        agent,
        type: "playtest",
        ...mergeReturnInstruction(target, dedupeKey, settings.build, repository ?? null, agent),
      });
      // build_key stays null for agent builds; the control API reads that as build_mode "agent".
      recorded = {
        ...base, status: "queued", reason: null, build_key: settings.build ? dedupeKey : null, instruction_id: instruction?.id ?? null,
      };
      await repo.insert(recorded);
      return "queued";
    });
    // 保存が確定した後に知らせる (トランザクションの中で外の処理を走らせない)。
    const committed = recorded as MergeReturnRecord | null;
    if (committed && this.deps.onRecorded) {
      try { this.deps.onRecorded(committed); } catch { /* 購読側の失敗で受付を失敗させない (購読側がログに残す) */ }
    }
    return status;
  }
}
