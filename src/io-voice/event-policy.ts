/**
 * Io の配信のうち、ブラウザへ渡してよいものを選ぶ純関数。
 *
 * Io は信頼できるローカルのサービスだが、形の違うものを画面へ素通しにはしない。
 * 渡すのは `avatar` (状態) と `speech` (読み上げ) だけ。
 *
 * @implements spec/feature/voice-buddy.md §API
 */
const AVATAR_STATES = new Set(["sleeping", "listening", "thinking", "speaking", "confirming", "unavailable"]);
const SPEECH_ID = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const BASE64 = /^[A-Za-z0-9+/]+={0,2}$/;

export type IoEvent =
  | { type: "avatar"; state: string; awake: boolean }
  | { type: "speech"; id: string; wav: string };

export function acceptIoEvent(raw: string): IoEvent | null {
  let value: unknown;
  try {
    value = JSON.parse(raw);
  } catch {
    return null;
  }
  if (!value || typeof value !== "object" || Array.isArray(value)) return null;
  const record = value as Record<string, unknown>;
  if (record.type === "avatar" && typeof record.state === "string" && AVATAR_STATES.has(record.state)) {
    return { type: "avatar", state: record.state, awake: record.awake === true };
  }
  if (record.type === "speech" && typeof record.id === "string" && SPEECH_ID.test(record.id)
    && typeof record.wav === "string" && record.wav.length > 0 && BASE64.test(record.wav)) {
    return { type: "speech", id: record.id.toLowerCase(), wav: record.wav };
  }
  return null;
}
