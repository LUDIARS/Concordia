import { contract } from './ontime-runtime.js'; /* augur-inject:import:79f5c529 */
import augurContract_83e1f46a from './scope.contract.js'; /* augur-inject:contract-predicate:c1d59f09 */
export function categoryLabels(category: string | null | undefined): string[] {
  return [...new Set((category ?? "").split(",").map(label => label.trim()).filter(Boolean))];
}

export function categoryLabel(value: string): string | null {
  const label = value.trim();
  return label && !label.includes(",") && !label.includes("\0") ? label : null;
}

export function isAutoLoopTarget(task: { project: string; category?: string | null },
  projects: ReadonlySet<string>, categories: ReadonlySet<string>): boolean {
  return projects.has(task.project) || categoryLabels(task.category).some(label => categories.has(label));
}
// @ts-expect-error augur-inject
isAutoLoopTarget = contract(isAutoLoopTarget, { ...augurContract_83e1f46a, contractId: 'auto-loop-webui-C-701', mode: 'observe', sample: 1, where: 'src/auto-loop/scope-policy.ts:10', rule: 'contract-wrap', id: '83e1f46a' }); /* augur-inject:contract-wrap:83e1f46a */
