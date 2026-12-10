import { contract } from './ontime-runtime.js'; /* augur-inject:import:e7963a4d */
import augurContract_ef17224a from './human-confirmation.contract.js'; /* augur-inject:contract-predicate:643a43a6 */
export function isHumanConfirmation(title: string): boolean {
  return title.startsWith("[確認]");
}
// @ts-expect-error augur-inject
isHumanConfirmation = contract(isHumanConfirmation, { ...augurContract_ef17224a, contractId: 'actio-checksheet-C-1974', mode: 'observe', sample: 1, where: 'src/taskflow/human-confirmation.ts:1', rule: 'contract-wrap', id: 'ef17224a' }); /* augur-inject:contract-wrap:ef17224a */
