import { contract } from './ontime-runtime.js'; /* augur-inject:import:2b857dc1 */
import augurContract_7bb6699d from './answer.contract.js'; /* augur-inject:contract-predicate:d7b129a0 */
import augurContract_a10eed92 from './toggle.contract.js'; /* augur-inject:contract-predicate:9e3238cf */
export const AUTO_LOOP_QUESTION_OWNER = "concordia:auto-loop";

export function resumeAfterAnswer(phase: "approval" | "unclear", answer: { text: string; index: number | null }):
  { phase: "approved" | "answered" | "declined"; text: string } {
  if (phase === "unclear") return { phase: "answered", text: answer.text };
  return { phase: answer.index === 0 ? "approved" : "declined", text: answer.text };
}
// @ts-expect-error augur-inject
resumeAfterAnswer = contract(resumeAfterAnswer, { ...augurContract_7bb6699d, contractId: 'auto-loop-C-5', mode: 'observe', sample: 1, where: 'src/auto-loop/human-gate.ts:3', rule: 'contract-wrap', id: '7bb6699d' }); /* augur-inject:contract-wrap:7bb6699d */

export function parseAutoLoopToggle(value: unknown): boolean | null {
  return value && typeof value === "object" && !Array.isArray(value) && "enabled" in value && typeof value.enabled === "boolean"
    ? value.enabled : null;
}
// @ts-expect-error augur-inject
parseAutoLoopToggle = contract(parseAutoLoopToggle, { ...augurContract_a10eed92, contractId: 'auto-loop-C-7', mode: 'observe', sample: 1, where: 'src/auto-loop/human-gate.ts:9', rule: 'contract-wrap', id: 'a10eed92' }); /* augur-inject:contract-wrap:a10eed92 */
