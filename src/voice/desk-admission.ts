import type { DeskService } from "../desk/service.js";
import type { VoiceRequest } from "./buddy-policy.js";
import type { DeskAdmission } from "./ports.js";
import { VOICE_REQUESTER } from "./voice-request-key.js";

export function submitVoiceRequest(desk: DeskService, key: string, request: VoiceRequest): DeskAdmission {
  const outcome = desk.submit({ requestKey: key, requester: VOICE_REQUESTER, provider: "claude", ...request });
  if (outcome.kind === "created" || outcome.kind === "existing") return { kind: "accepted", id: outcome.request.id };
  if (outcome.kind === "disabled") return { kind: "rejected", say: "依頼窓口の受付が止まっています。" };
  return { kind: "rejected", say: "この提案を依頼窓口で受け付けられませんでした。" };
}

export function findVoiceRequest(desk: DeskService, key: string): string | null {
  const request = desk.repo.findByKey(key);
  return request?.requester === VOICE_REQUESTER ? request.id : null;
}
