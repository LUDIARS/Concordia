import type { SettingsStore } from "../admin/settings-store.js";
import { VOICE_KEYS, VOICE_CONFIRM_MS, VOICE_FOLLOWUP_MS } from "../config/settings/definitions/voice.js";
import { wakeUtterance } from "./wake-policy.js";

export interface VoiceSettings {
  enabled: boolean;
  wakePhrases: string[];
  confirmMs: number;
  followupMs: number;
  model?: string;
  voicevox?: { url: string; speaker: number };
}

export function readVoiceSettings(store: SettingsStore): VoiceSettings {
  const rawPhrases = store.get(VOICE_KEYS.wakePhrases);
  let storedPhrases: unknown;
  try {
    storedPhrases = JSON.parse(rawPhrases ?? "[]");
  } catch {
    storedPhrases = []; // Invalid persisted list must leave the wake gate closed.
  }
  const wakePhrases = Array.isArray(storedPhrases)
    ? storedPhrases.filter((item): item is string => typeof item === "string" && wakeUtterance(item, [item], false) !== null)
    : [];
  const speaker = store.get(VOICE_KEYS.voicevoxSpeaker);
  const url = store.get(VOICE_KEYS.voicevoxUrl)?.trim();
  const model = store.get(VOICE_KEYS.model)?.trim();
  return {
    enabled: store.getBoolean(VOICE_KEYS.enabled, false),
    wakePhrases,
    confirmMs: milliseconds(store.get(VOICE_KEYS.confirmMs), VOICE_CONFIRM_MS),
    followupMs: milliseconds(store.get(VOICE_KEYS.followupMs), VOICE_FOLLOWUP_MS),
    ...(model ? { model } : {}),
    ...(url && speaker !== null && /^\d+$/.test(speaker) ? { voicevox: { url, speaker: Number(speaker) } } : {}),
  };
}

function milliseconds(raw: string | null, fallback: number): number {
  const value = Number(raw);
  return Number.isInteger(value) && value >= 1000 && value <= 120_000 ? value : fallback;
}
