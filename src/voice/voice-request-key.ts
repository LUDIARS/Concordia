import { webRequestKey } from "../desk/desk-request-policy.js";

const UUID = /^[\da-f]{8}-[\da-f]{4}-[\da-f]{4}-[\da-f]{4}-[\da-f]{12}$/i;
const PREFIX = "web:voice-";
export const VOICE_REQUESTER = "voice-buddy";

export function isUtteranceId(id: string): boolean {
  return UUID.test(id);
}

export function voiceRequestKey(id: string): string | null {
  return isUtteranceId(id) ? webRequestKey(`voice-${id.toLowerCase()}`) : null;
}

export function isVoiceRequest(key: string): boolean {
  return key.startsWith(PREFIX) && isUtteranceId(key.slice(PREFIX.length));
}
