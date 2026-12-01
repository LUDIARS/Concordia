import { contract } from './ontime-runtime.js'; /* augur-inject:import:190a53f2 */
import augurContract_82773f0d from './delivery.contract.js'; /* augur-inject:contract-predicate:29ae1d11 */
export function deliveryAction(messageId: string | null, reserved: boolean, found: boolean):
  "skip" | "send" | "recovered" | "reconcile" {
  if (messageId) return "skip";
  if (reserved) return "send";
  return found ? "recovered" : "reconcile";
}
// @ts-expect-error augur-inject
deliveryAction = contract(deliveryAction, { ...augurContract_82773f0d, contractId: 'auto-loop-C-6', mode: 'observe', sample: 1, where: 'src/auto-loop/delivery.ts:1', rule: 'contract-wrap', id: '82773f0d' }); /* augur-inject:contract-wrap:82773f0d */
