/**
 * io-voice モジュールの起動設定。
 *
 * 宛先 `IO_URL` は Excubitor topology が Io の catalog (`provides`) から注入する。ハードコードしない。
 * Io は 127.0.0.1 にしか bind しないので、loopback 以外の宛先は受け付けない (誤設定で外へ声を流さない)。
 *
 * @implements spec/feature/voice-buddy.md §設定
 */
export type IoVoiceMode = "embedded" | "off";

export function readIoVoiceMode(env: NodeJS.ProcessEnv = process.env): IoVoiceMode {
  return env.CONCORDIA_IO_VOICE_MODE?.trim().toLowerCase() === "embedded" ? "embedded" : "off";
}

export function parseIoUrl(raw: string | undefined): string | null {
  const value = raw?.trim();
  if (!value) return null;
  let url: URL;
  try {
    url = new URL(value);
  } catch {
    return null;
  }
  const loopback = ["127.0.0.1", "localhost", "[::1]"].includes(url.hostname);
  if (url.protocol !== "http:" || !loopback || url.username || url.password || url.search || url.hash) return null;
  if (url.pathname !== "/" && url.pathname !== "") return null;
  return `${url.protocol}//${url.host}`;
}
