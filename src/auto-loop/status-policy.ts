import type { Candidate } from "./policy.js";
import { isHumanConfirmation } from "../taskflow/human-confirmation.js";
import type { LoopTask } from "./repository.js";
import { categoryLabels, isAutoLoopTarget } from "./scope-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:25d0744e */
import augurContract_dfab064a from './status-count.contract.js'; /* augur-inject:contract-predicate:340e0250 */

export type Counts = ReturnType<typeof emptyCounts>;
export type Bucket = keyof Counts;
export interface CountedTask {
  reference: string;
  project: string;
  labels: string[];
  bucket: Bucket;
}

export interface StatusCounts {
  total: Counts;
  projects: Map<string, Counts>;
  categories: Map<string, Counts>;
}

export function emptyCounts() {
  return { waiting: 0, processing: 0, humanReply: 0, implementedReview: 0, failed: 0, timedOut: 0 };
}

function bucketOf(row: LoopTask | undefined, task: Candidate | undefined, isWaiting: boolean): Bucket | undefined {
  switch (row?.phase) {
    case "reserved":
    case "delegated":
    case "pr_submitted":
    case "stopping":
      return "processing";
    case "failed":
      return "failed";
    case "timed_out":
      return "timedOut";
    case "preflight_needed":
    case "preconfirm":
    case "unclear":
    case "implemented":
      if (task?.status === "done" || task?.status === "cancelled") return undefined;
      return row.phase === "implemented" ? "implementedReview" : "humanReply";
    case "completed":
    case "declined":
      return undefined;
    default:
      return isWaiting ? "waiting" : undefined;
  }
}

export function classifyAutoLoopTasks(tasks: readonly Candidate[], tracked: readonly LoopTask[],
  projects: ReadonlySet<string>, categories: ReadonlySet<string>, stampede = false): CountedTask[] {
  const actio = new Map(tasks.map(task => [task.reference, task]));
  const ledger = new Map(tracked.map(row => [row.reference, row]));
  const items: CountedTask[] = [];
  for (const reference of new Set([...actio.keys(), ...ledger.keys()])) {
    const task = actio.get(reference);
    const row = ledger.get(reference);
    const project = task?.project ?? row?.project;
    if (!project) continue;
    const waiting = task?.status === "pending" && !task.assigned && !isHumanConfirmation(task.title)
      && (stampede || isAutoLoopTarget(task, projects, categories));
    const bucket = bucketOf(row, task, waiting);
    if (bucket) items.push({ reference, project, labels: categoryLabels(task ? task.category : row?.category), bucket });
  }
  return items;
}

export function countAutoLoopStatus(items: readonly CountedTask[]): StatusCounts {
  const total = emptyCounts();
  const projects = new Map<string, Counts>();
  const categories = new Map<string, Counts>();
  function increment(groups: Map<string, Counts>, key: string, bucket: Bucket): void {
    const counts = groups.get(key) ?? emptyCounts();
    counts[bucket]++;
    groups.set(key, counts);
  }
  for (const item of new Map(items.map(item => [item.reference, item])).values()) {
    total[item.bucket]++;
    increment(projects, item.project, item.bucket);
    for (const label of new Set(item.labels)) increment(categories, label, item.bucket);
  }
  return { total, projects, categories };
}
// @ts-expect-error augur-inject
countAutoLoopStatus = contract(countAutoLoopStatus, { ...augurContract_dfab064a, contractId: 'auto-loop-webui-C-702', mode: 'observe', sample: 1, where: 'src/auto-loop/status-policy.ts:62', rule: 'contract-wrap', id: 'dfab064a' }); /* augur-inject:contract-wrap:dfab064a */
