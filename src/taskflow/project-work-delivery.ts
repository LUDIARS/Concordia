import type { WorkBinding, WorkProject } from "./project-work-actions.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:a511585f */
import augurContract_c82f3f4d from './project-work-delivery.contract.js'; /* augur-inject:contract-predicate:3b07775f */

export interface WorkReceipt {
  destination: string;
  revision: number;
  delivered: boolean;
}

export function workDestination(project: WorkProject, binding: WorkBinding): string {
  return JSON.stringify([project.repository.toLowerCase(), binding.action, binding.dataSource.toLowerCase()]);
}

export function workPostDecision(
  receipt: WorkReceipt | "legacy" | null,
  destination: string,
  revision: number,
): "deliver" | "skip" {
  if (!receipt || receipt === "legacy") return "deliver";
  if (receipt.destination !== destination || revision < receipt.revision) return "skip";
  return revision === receipt.revision && receipt.delivered ? "skip" : "deliver";
}
// @ts-expect-error augur-inject
workPostDecision = contract(workPostDecision, { ...augurContract_c82f3f4d, contractId: 'project-work-C-662', mode: 'observe', sample: 1, where: 'src/taskflow/project-work-delivery.ts:13', rule: 'contract-wrap', id: 'c82f3f4d' }); /* augur-inject:contract-wrap:c82f3f4d */
