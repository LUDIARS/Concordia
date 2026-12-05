export type AvatarState = "sleeping" | "listening" | "thinking" | "speaking" | "confirming" | "unavailable";

export interface IoStatus {
  awake: boolean;
  microphone: boolean;
  speaker: boolean;
  audio_source: "device" | "remote";
  avatar: AvatarState;
  proposal_id: string | null;
  persona: { enabled: boolean; source: "histrio" | "fallback"; reason: string };
  wake_names: string[];
}

export interface AvatarEvent {
  type: "avatar";
  state: AvatarState;
  awake: boolean;
}

export interface SpeechEvent {
  type: "speech";
  id: string;
  wav: string;
}

async function send<T>(path: string, options: RequestInit = {}): Promise<T | null> {
  const response = await fetch(`/v1/io/${path}`, { ...options, cache: "no-store" });
  if (!response.ok) throw new Error(`イオへの通信に失敗しました (${response.status})`);
  return response.status === 204 ? null : response.json() as Promise<T>;
}

export async function ioStatus(signal: AbortSignal): Promise<IoStatus> {
  const status = await send<IoStatus>("status", { signal });
  if (!status) throw new Error("イオの状態を読めませんでした");
  return status;
}

function bytes(base64: string): Uint8Array<ArrayBuffer> {
  const binary = atob(base64);
  const result = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) result[i] = binary.charCodeAt(i);
  return result;
}

export async function sendUtterance(wavBase64: string): Promise<{ state: "queued" | "ignored" } | null> {
  return send("utterances", {
    method: "POST",
    headers: { "content-type": "audio/wav", "x-io-utterance-id": crypto.randomUUID() },
    body: bytes(wavBase64),
    signal: AbortSignal.timeout(15_000),
  });
}

export async function reportPlayed(id: string): Promise<void> {
  await send(`speech/${id}/played`, { method: "POST", signal: AbortSignal.timeout(5_000) });
}

export async function cancelProposal(id: string): Promise<void> {
  await send(`proposals/${id}/cancel`, { method: "POST", signal: AbortSignal.timeout(5_000) });
}

export function openIoEvents(handlers: {
  avatar(event: AvatarEvent): void;
  speech(event: SpeechEvent): void;
  connection(open: boolean): void;
}): () => void {
  const source = new EventSource("/v1/io/events");
  const parse = <T,>(event: Event): T | null => {
    try {
      return JSON.parse((event as MessageEvent<string>).data) as T;
    } catch {
      return null;
    }
  };
  source.addEventListener("avatar", event => { const data = parse<AvatarEvent>(event); if (data) handlers.avatar(data); });
  source.addEventListener("speech", event => { const data = parse<SpeechEvent>(event); if (data) handlers.speech(data); });
  source.onopen = () => handlers.connection(true);
  source.onerror = () => handlers.connection(false); // EventSource は自分で繋ぎ直す
  return () => source.close();
}
