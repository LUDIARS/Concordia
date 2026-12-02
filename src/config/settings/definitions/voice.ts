import type { SettingDefinition } from "../types.js";

export const VOICE_CONFIRM_MS = 5000;
export const VOICE_FOLLOWUP_MS = 30_000;
export const VOICE_KEYS = {
  enabled: "admin.voice_enabled",
  wakePhrases: "admin.voice_wake_phrases",
  confirmMs: "admin.voice_confirm_window_ms",
  followupMs: "admin.voice_followup_window_ms",
  model: "admin.voice_model",
  voicevoxUrl: "admin.voice_voicevox_url",
  voicevoxSpeaker: "admin.voice_voicevox_speaker",
};

const editable = { section: "session", editable: true, envName: null } as const;

export const VOICE_SETTINGS: readonly SettingDefinition[] = [
  { ...editable, key: "voice.enabled", dbKey: VOICE_KEYS.enabled, label: "音声バディ", description: "音声で依頼窓口を利用する。合図の言葉の登録が必要。", kind: "boolean", defaultValue: false },
  { ...editable, key: "voice.wake_phrases", dbKey: VOICE_KEYS.wakePhrases, label: "合図の言葉", description: "一行に一つ、発話の先頭で使う言葉を登録する。", kind: "string-list", defaultValue: [] },
  { ...editable, key: "voice.confirm_window_ms", dbKey: VOICE_KEYS.confirmMs, label: "音声依頼の確認時間 (ms)", description: "提案を取り消せる時間。", kind: "integer", minValue: 1000, maxValue: 120_000, defaultValue: VOICE_CONFIRM_MS },
  { ...editable, key: "voice.followup_window_ms", dbKey: VOICE_KEYS.followupMs, label: "音声会話の継続時間 (ms)", description: "合図なしで会話を続けられる時間。", kind: "integer", minValue: 1000, maxValue: 120_000, defaultValue: VOICE_FOLLOWUP_MS },
  { ...editable, key: "voice.model", dbKey: VOICE_KEYS.model, label: "音声バディのモデル", description: "空欄では共有ランナーの既定モデルを使う。", kind: "string", defaultValue: null },
  { ...editable, key: "voice.voicevox_url", dbKey: VOICE_KEYS.voicevoxUrl, label: "VOICEVOX の URL", description: "指定しない場合はブラウザで読み上げる。", kind: "string", defaultValue: null },
  { ...editable, key: "voice.voicevox_speaker", dbKey: VOICE_KEYS.voicevoxSpeaker, label: "VOICEVOX の話者 ID", description: "VOICEVOX で音声合成する話者。", kind: "integer", minValue: 0, defaultValue: null },
  { section: "session", key: "voice.stt_url", dbKey: null, envName: "LUDELLUS_STT_URL", label: "音声聞き取りの接続先", description: "Excubitor が供給する Ludellus の内部 URL。", kind: "string", defaultValue: null, editable: false },
];
