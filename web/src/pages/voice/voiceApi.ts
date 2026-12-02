export interface VoiceStatus {
  enabled: boolean;
  stt: boolean;
  tts: boolean;
  wake_phrases: string[];
  confirm_window_ms: number;
  followup_window_ms: number;
  reason: string | null;
}

export interface VoiceProposal {
  id: string;
  body: string;
  project: string;
  confirm_at: number;
}

export interface VoiceSpeech {
  say?: string;
  audio_wav_base64?: string;
}

interface VoiceAnswer extends VoiceSpeech {
  state: "ignored" | "listening" | "answered" | "proposed" | "unavailable";
  proposal?: VoiceProposal;
}

interface ProposalAnswer extends VoiceSpeech {
  state: "submitted" | "cancelled" | "expired" | "unknown";
  request_id?: string;
}

interface VoiceNotices {
  notices: Array<{ id: string; at: number; say: string }>;
  cursor: number;
}

async function send<T>(path: string, options: RequestInit = {}): Promise<T> {
  const response = await fetch(`/v1/voice/${path}`, { ...options, cache: "no-store" });
  if (!response.ok) throw new Error(`音声バディへの通信に失敗しました (${response.status})`);
  return response.json() as Promise<T>;
}

export function voiceStatus(signal: AbortSignal): Promise<VoiceStatus> {
  return send("status", { signal });
}

export function voiceNotices(after: number, signal: AbortSignal): Promise<VoiceNotices> {
  return send(`notices?after=${after}`, { signal });
}

export function sendUtterance(client: string, audio_wav_base64: string): Promise<VoiceAnswer> {
  return send("utterances", {
    method: "POST", headers: { "content-type": "application/json", "x-voice-client": client },
    body: JSON.stringify({ utterance_id: crypto.randomUUID(), audio_wav_base64 }),
    signal: AbortSignal.timeout(60_000),
  });
}

export function sendProposal(client: string, id: string, action: "confirm" | "cancel"): Promise<ProposalAnswer> {
  return send(`proposals/${id}/${action}`, {
    method: "POST", headers: { "x-voice-client": client }, signal: AbortSignal.timeout(12_000),
  });
}
