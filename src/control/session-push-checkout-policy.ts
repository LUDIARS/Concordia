import type { WorkspaceCheckoutScope } from "../implementation-tools/repo-context.js";
import type { ProjectStartupWorkflow } from "./project-startup-workflow.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:c208d84d */
import augurContract_8d908731 from './session-push-checkout-policy.contract.js'; /* augur-inject:contract-predicate:1903192d */

export function admitsSessionPushCheckout(scope: WorkspaceCheckoutScope, workflow: ProjectStartupWorkflow): boolean {
  return scope === "workspace" || (scope === "root-worktree" && workflow === "github");
}
// @ts-expect-error augur-inject
admitsSessionPushCheckout = contract(admitsSessionPushCheckout, { ...augurContract_8d908731, contractId: 'workspace-root-push-C-1', mode: 'observe', sample: 1, where: 'src/control/session-push-checkout-policy.ts:4', rule: 'contract-wrap', id: '8d908731' }); /* augur-inject:contract-wrap:8d908731 */
