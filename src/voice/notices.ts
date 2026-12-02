import { shortenSpeech } from "./buddy-policy.js";
import { isVoiceRequest } from "./voice-request-key.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:36ad9f76 */
import augurContract_63dc5907 from './notices.contract.js'; /* augur-inject:contract-predicate:fd70bf0a */

interface NoticeRequest {
  id: string;
  request_key: string;
  body: string;
  state: string;
  created_at: number;
  updated_at: number;
}

interface NoticeCard {
  id: string;
  requestId: string;
  raised_at: number;
  summary: string;
}

export interface VoiceNotice {
  id: string;
  at: number;
  request_id: string;
  kind: "accepted" | "finished" | "launch_failed" | "card_opened";
  say: string;
}

export function voiceNotices(requests: readonly NoticeRequest[], cards: readonly NoticeCard[], after: number):
  { notices: VoiceNotice[]; cursor: number } {
  const byEvent = new Map<string, VoiceNotice>();
  function add(request_id: string, kind: VoiceNotice["kind"], at: number, say: string, suffix = "") {
    if (at <= after) return;
    const id = `${request_id}:${kind}${suffix}`;
    byEvent.set(id, { id, at, request_id, kind, say: shortenSpeech(say) });
  }
  const voiceIds = new Set<string>();
  for (const request of requests) {
    if (!isVoiceRequest(request.request_key)) continue;
    voiceIds.add(request.id);
    const title = shortenSpeech(request.body.split(/\r?\n/u, 1)[0] ?? "", 60);
    add(request.id, "accepted", request.created_at, `「${title}」を受け付けました。`);
    if (request.state === "finished") add(request.id, "finished", request.updated_at, `「${title}」が完了しました。`);
    if (request.state === "launch_failed") add(request.id, "launch_failed", request.updated_at, `「${title}」を開始できませんでした。`);
  }
  for (const card of cards) {
    if (voiceIds.has(card.requestId)) {
      add(card.requestId, "card_opened", card.raised_at, `判断をお待ちしています。${card.summary}`, `:${card.id}`);
    }
  }
  const notices = Array.from(byEvent.values()).sort((a, b) => a.at - b.at || a.id.localeCompare(b.id));
  return { notices, cursor: notices.at(-1)?.at ?? after };
}
// @ts-expect-error augur-inject
voiceNotices = contract(voiceNotices, { ...augurContract_63dc5907, contractId: 'voice-buddy-C-804', mode: 'observe', sample: 1, where: 'src/voice/notices.ts:28', rule: 'contract-wrap', id: '63dc5907' }); /* augur-inject:contract-wrap:63dc5907 */
