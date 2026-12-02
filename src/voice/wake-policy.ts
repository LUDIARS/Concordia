import { contract } from './ontime-runtime.js'; /* augur-inject:import:3c3b0243 */
import augurContract_21636ebe from './wake-policy.contract.js'; /* augur-inject:contract-predicate:bce78f02 */
const leadingPunctuation = /^[\s\p{P}]+/u;

function normalize(text: string): string {
  return text.normalize("NFKC").trim().replace(/\s+/gu, " ").replace(leadingPunctuation, "");
}

/** null は会話に入れない発話、空文字は合図だけの発話。 */
export function wakeUtterance(text: string, phrases: readonly string[], followup: boolean): string | null {
  const utterance = normalize(text);
  const normalized = utterance.toLowerCase();
  const cues = phrases.map(normalize).map(cue => cue.replace(/[\s\p{P}]+$/u, ""))
    .filter(Boolean).sort((a, b) => b.length - a.length);
  for (const cue of cues) {
    if (!normalized.startsWith(cue.toLowerCase())) continue;
    // 英数字の合図は単語の先頭部分だけでは一致させない。日本語には区切りが無い場合もある。
    if (/[A-Za-z0-9]$/.test(cue) && /^[A-Za-z0-9]/.test(utterance.slice(cue.length))) continue;
    return utterance.slice(cue.length).replace(leadingPunctuation, "");
  }
  return followup ? utterance : null;
}
// @ts-expect-error augur-inject
wakeUtterance = contract(wakeUtterance, { ...augurContract_21636ebe, contractId: 'voice-buddy-C-801', mode: 'observe', sample: 1, where: 'src/voice/wake-policy.ts:8', rule: 'contract-wrap', id: '21636ebe' }); /* augur-inject:contract-wrap:21636ebe */
