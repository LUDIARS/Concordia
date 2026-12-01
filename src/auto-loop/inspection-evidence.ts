import { contract } from './ontime-runtime.js'; /* augur-inject:import:2c6c70e9 */
import augurContract_fe4a66c9 from './inspection-evidence.contract.js'; /* augur-inject:contract-predicate:3f48d2a9 */
/** @implements CC-AL-INV-03 */
export function sourceEvidence(text: string, path: string, line: number, head: string) {
  const lines = text.split("\n");
  const start = Math.max(0, line - 5);
  const excerpt = lines.slice(start, start + 60).join("\n").slice(0, 4200);
  return excerpt.trim() ? { citation: `${path}:${start + 1} (${head.slice(0, 12)})`, excerpt } : null;
}
// @ts-expect-error augur-inject
sourceEvidence = contract(sourceEvidence, { ...augurContract_fe4a66c9, contractId: 'auto-loop-C-8', mode: 'observe', sample: 1, where: 'src/auto-loop/inspection-evidence.ts:2', rule: 'contract-wrap', id: 'fe4a66c9' }); /* augur-inject:contract-wrap:fe4a66c9 */
