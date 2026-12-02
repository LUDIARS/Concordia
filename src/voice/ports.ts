import type { BuddyReply, VoiceRequest } from "./buddy-policy.js";
import type { VoiceSettings } from "./settings.js";

export interface VoiceTurn {
  heard: string;
  said: string;
}

export interface BuddyContext {
  recentRequests: ReadonlyArray<{ title: string; state: string }>;
  openCardCount: number;
  openCardSummaries: readonly string[];
  projects: ReadonlyArray<{ code: string; name: string }>;
}

export type DeskAdmission = { kind: "accepted"; id: string } | { kind: "rejected"; say: string };

export interface VoicePorts {
  now(): number;
  settings(): VoiceSettings;
  costBlocked(): boolean;
  sttConfigured(): boolean;
  sttAvailable(): Promise<boolean>;
  ttsAvailable(settings: VoiceSettings): Promise<boolean>;
  transcribe(wav: Uint8Array): Promise<string>;
  speak(say: string, settings: VoiceSettings): Promise<string | undefined>;
  context(): BuddyContext;
  reply(heard: string, history: readonly VoiceTurn[], context: BuddyContext, model?: string): Promise<BuddyReply | null>;
  submit(key: string, request: VoiceRequest): DeskAdmission | Promise<DeskAdmission>;
  findAccepted(key: string): string | null | Promise<string | null>;
}
