import type { Awaitable } from "../../shared/awaitable.js";
import { createHash } from "node:crypto";
import { INSTRUCTION_POST_MAX_CHARS, neutralizeLine } from "../../agent-instructions/instruction-posts.js";
import type { InstructionRecord } from "../../agent-instructions/instruction-service.js";
import type { ScheduledCloudOrigin } from "../../cloud-work/eligibility.js";
import { assessKaizenProposal, KAIZEN_MAX_PROPOSALS, type KaizenProposal } from "./kaizen-proposal.js";
import { buildAgentJobResultPost } from "./result-post.js";
import { contract } from '../ontime-runtime.js'; /* augur-inject:import:faa64e07 */
import augurContract_bd3ea829 from './kaizen-applier.contract.js'; /* augur-inject:contract-predicate:63085e55 */

export type KaizenFix = Extract<KaizenProposal, { kind: "cloud_fix" }>;

export interface KaizenJudgment {
  key: string;
  project: string | null;
  summary: string;
}

export interface KaizenLaunchProposalInput {
  readonly kind: "kaizen-fix";
  readonly sourceKey: string;
  readonly project: string;
  readonly title: string;
  readonly body: string;
  readonly originRef: string;
  readonly issuer: string;
}

export interface KaizenApplicationPlan {
  readonly proposals: readonly {
    readonly index: number;
    readonly input: KaizenLaunchProposalInput;
    readonly reason: string;
  }[];
  readonly judgments: readonly {
    readonly index: number;
    readonly input: KaizenJudgment;
  }[];
  readonly rejected: number;
}

export interface KaizenApplierPorts {
  projects(): ReadonlyMap<string, string>;
  /** 修正案を launch_proposals (kind: "kaizen-fix", state: "pending") として登録する。 */
  propose(input: KaizenLaunchProposalInput): Awaitable<{ proposal: { id: string; state: string }; created: boolean }>;
  /** 提案登録後に管制カード (kaizen-proposal) を同期する任意フック。 */
  syncCards?: () => Awaitable<unknown>;
  /** human_judgment 提案・登録失敗時の判断カードを作成する。 */
  card(input: KaizenJudgment): Awaitable<unknown>;
  /** 旧自動投入ポート (互換型として任意残置。段 4 以降は一切呼ばない)。 */
  limit?: () => number;
  target?: (repo: string) => Promise<{ repositoryKey: string; targetId: string } | null>;
  submit?: (key: string, repo: string, proposal: KaizenFix, target: { repositoryKey: string; targetId: string },
    mayLaunch: () => boolean, job: ScheduledCloudOrigin) => Promise<{ state: string; taskReference?: string }>;
}

function dependencyProjectCodes(params: unknown): Set<string> {
  const repos = (params as { data?: { repos?: unknown } } | null)?.data?.repos;
  const codes = new Set<string>();
  if (Array.isArray(repos)) {
    for (const repo of repos as Array<{ code?: unknown } | null>) {
      if (typeof repo?.code === "string") codes.add(repo.code);
    }
  }
  return codes;
}

/**
 * 純関数: kaizen-daily / deps-sweep-daily の結果から、クラウド自動投入や委託を一切行わず
 * `kaizen-fix` 提案 (`launch_proposals`) と `human_judgment` カードの登録計画だけを組み立てる。
 */
export function planKaizenApplications(
  record: Pick<InstructionRecord, "id" | "agent" | "resultDetail" | "params">,
  allowedProjects: ReadonlySet<string>,
  job: ScheduledCloudOrigin = "kaizen-daily",
): KaizenApplicationPlan {
  const detail = record.resultDetail as { proposals?: unknown } | null;
  const items = Array.isArray(detail?.proposals) ? detail.proposals : [];
  const isDepsSweep = job === "deps-sweep-daily";
  let rejected = Array.isArray(detail?.proposals) || detail?.proposals === undefined
    ? Math.max(0, items.length - KAIZEN_MAX_PROPOSALS)
    : 1;
  const runKey = createHash("sha256").update(record.id).digest("hex");
  const seen = new Set<string>();
  const proposals: Array<{ index: number; input: KaizenLaunchProposalInput; reason: string }> = [];
  const judgments: Array<{ index: number; input: KaizenJudgment }> = [];

  for (const [index, item] of items.slice(0, KAIZEN_MAX_PROPOSALS).entries()) {
    const proposal = assessKaizenProposal(item, allowedProjects);
    if (proposal.kind === "rejected") {
      rejected++;
      continue;
    }
    const key = `kaizen-${runKey}-${index + 1}`;
    if (proposal.kind === "cloud_fix") {
      if (isDepsSweep) {
        const identity = JSON.stringify([proposal.project, proposal.instruction]);
        if (seen.has(identity)) continue;
        seen.add(identity);
      }
      proposals.push({
        index,
        reason: proposal.reason,
        input: {
          kind: "kaizen-fix",
          sourceKey: key,
          project: proposal.project,
          title: proposal.title,
          body: proposal.instruction,
          originRef: record.id,
          issuer: record.agent,
        },
      });
      continue;
    }
    const title = neutralizeLine(proposal.title, 100);
    judgments.push({
      index,
      input: {
        key,
        project: proposal.project,
        summary: ["人間の判断が必要", title, neutralizeLine(proposal.reason, 175)].filter(Boolean).join(" ／ "),
      },
    });
  }

  return { proposals, judgments, rejected };
}
// @ts-expect-error augur-inject
planKaizenApplications = contract(planKaizenApplications, { ...augurContract_bd3ea829, contractId: 'kaizen-agent-proposals-C-2301', mode: 'observe', sample: 1, where: 'src/scheduler/agent-jobs/kaizen-applier.ts:70', rule: 'contract-wrap', id: 'bd3ea829' }); /* augur-inject:contract-wrap:bd3ea829 */

export async function applyKaizenResult(
  record: InstructionRecord,
  ports: KaizenApplierPorts,
  _mayLaunch: () => boolean = () => false,
  job: ScheduledCloudOrigin = "kaizen-daily",
): Promise<string> {
  const projects = ports.projects();
  const isDepsSweep = job === "deps-sweep-daily";
  const inspected = isDepsSweep ? dependencyProjectCodes(record.params) : null;
  const allowed = new Set([...projects.keys()].filter((code) => inspected === null || inspected.has(code)));
  const plan = planKaizenApplications(record, allowed, job);

  let proposed = 0;
  let cards = 0;
  let failed = 0;
  const lines: string[] = [];

  for (const entry of plan.proposals) {
    try {
      await ports.propose(entry.input);
      proposed++;
      lines.push(`- 提案 #${entry.index + 1} ${neutralizeLine(entry.input.title, 65)}`);
    } catch {
      failed++;
      const title = neutralizeLine(entry.input.title, 100);
      await ports.card({
        key: entry.input.sourceKey,
        project: entry.input.project,
        summary: ["提案を登録できません", title, neutralizeLine(entry.reason, 175)].filter(Boolean).join(" ／ "),
      });
      cards++;
      lines.push(`- カード #${entry.index + 1} 提案を登録できません`);
    }
  }

  for (const entry of plan.judgments) {
    await ports.card(entry.input);
    cards++;
    lines.push(`- カード #${entry.index + 1} 人間の判断が必要`);
  }

  if (proposed > 0 && ports.syncCards) {
    try {
      await ports.syncCards();
    } catch {
      // 提案自体は永続化済み。カード同期失敗で提案の登録を取り消さない (CC-NODE-07)。
    }
  }

  const report = buildAgentJobResultPost("提案", {
    jobName: job,
    title: record.title,
    agent: record.agent,
    status: "done",
    summary: record.resultSummary ?? "",
    detail: record.resultDetail,
    instructionId: record.id,
    application: true,
  });
  const body = [
    `${isDepsSweep ? "日次依存関係点検" : "日次カイゼン"} ${record.id} — 実装提案 ${proposed} 件・判断カード ${cards} 件・登録失敗 ${failed} 件・不正または件数超過 ${plan.rejected} 件`,
    ...lines.slice(0, 8),
    report,
  ].join("\n");
  return Array.from(body).slice(0, INSTRUCTION_POST_MAX_CHARS).join("");
}
