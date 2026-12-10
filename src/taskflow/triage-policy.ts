import { contract } from './ontime-runtime.js'; /* augur-inject:import:8fce05f4 */
import { isHumanConfirmation } from "./human-confirmation.js";
import augurContract_80653c95 from './triage-policy-c-972.contract.js'; /* augur-inject:contract-predicate:ceecd309 */
import augurContract_e451790e from './triage-policy-c-973.contract.js'; /* augur-inject:contract-predicate:eb941db9 */
const STALE_MS = 14 * 24 * 60 * 60 * 1000;
const WORKFLOW_SOURCE = "concordia.taskflow.v3";

export const TRIAGE_LABEL = {
  unmet: "自動生成の未達記録", review: "人の確認待ち", duplicate: "重複", stale: "14 日超の放置", work: "実作業",
} as const;
export type TriageCategory = keyof typeof TRIAGE_LABEL;

export interface TriageTask {
  id: string;
  title: string;
  body: string;
  revision: string;
  team: string | null;
  source: string | null;
  status: string;
  working: boolean;
  createdAt: string;
  lastChanged: string;
  prs: string[];
}

export interface TriageEntry {
  task: TriageTask;
  category: TriageCategory;
  reason: string;
  keep?: TriageTask;
}

export type TriageTarget = Pick<TriageTask, "id" | "title" | "revision">;
export interface TriageCancellation {
  task: TriageTarget;
  keep?: TriageTarget;
  reason: string;
}

/** CC-TF-TRIAGE-01: Classify one project/owner scope, selecting the oldest exact copy to keep. */
export function classifyTriageTasks(tasks: readonly TriageTask[], now: number): TriageEntry[] {
  const ordered = [...tasks].sort((a, b) => a.createdAt.localeCompare(b.createdAt) || a.id.localeCompare(b.id));
  const copies = new Map<string, TriageTask>();
  return ordered.map(task => {
    if (task.source === WORKFLOW_SOURCE && /^未達受け入れ条件\s*[:：]/u.test(task.title)) {
      return { task, category: "unmet", reason: "過去の条件別の自動生成。本文を記録として残して閉じる候補。" };
    }
    if (isHumanConfirmation(task.title)) {
      const reason = task.prs.length ? `対応 PR ${task.prs.join("、")} の確認を依頼。` : "対応 PR を特定して確認を依頼。";
      return { task, category: "review", reason };
    }
    if (task.body.trim()) {
      const key = JSON.stringify([task.team, task.source, task.title, task.body]);
      const keep = copies.get(key);
      if (keep) return { task, keep, category: "duplicate", reason: `同じチーム・発行元・タイトル・本文。actio:${keep.id} を保持。` };
      copies.set(key, task);
    }
    if (now - Date.parse(task.lastChanged) > STALE_MS) {
      return { task, category: "stale", reason: `最終更新 ${task.lastChanged}。必要性と担当を確認。` };
    }
    return { task, category: "work", reason: "実作業の候補として保持。" };
  });
}
// @ts-expect-error augur-inject
classifyTriageTasks = contract(classifyTriageTasks, { ...augurContract_80653c95, contractId: 'actio-triage-C-972', mode: 'observe', sample: 1, where: 'src/taskflow/triage-policy.ts:38', rule: 'contract-wrap', id: '80653c95' }); /* augur-inject:contract-wrap:80653c95 */

/** CC-TF-TRIAGE-02: Recheck every approved target and any duplicate's survivor before writing. */
export function cancellationAction(proposal: TriageCancellation, target: TriageTask | null,
  kept: TriageTask | null): "cancel" | "changed" {
  const matches = (expected: TriageTarget, actual: TriageTask | null): boolean =>
    actual?.id === expected.id && actual.status === "open" && !actual.working && actual.revision === expected.revision;
  if (!matches(proposal.task, target) || (proposal.keep && !matches(proposal.keep, kept))) return "changed";
  return "cancel";
}
// @ts-expect-error augur-inject
cancellationAction = contract(cancellationAction, { ...augurContract_e451790e, contractId: 'actio-triage-C-973', mode: 'observe', sample: 1, where: 'src/taskflow/triage-policy.ts:63', rule: 'contract-wrap', id: 'e451790e' }); /* augur-inject:contract-wrap:e451790e */
