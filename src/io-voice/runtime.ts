import type { IoVoiceApiDeps } from "../api/io-voice.js";
import { parseIoUrl, readIoVoiceMode } from "./config.js";
import { IoRelay } from "./relay.js";

/**
 * io-voice モジュールを組み立てる。off (既定) なら何も作らず、/voice と /v1/io/* は mount されない。
 * embedded で `IO_URL` が無い・不正なときも mount はし、Io 不通として 503 を返す (無言で消えない)。
 *
 * @implements spec/feature/voice-buddy.md §構成
 */
export function createIoVoiceRuntime(env: NodeJS.ProcessEnv = process.env): IoVoiceApiDeps | undefined {
  if (readIoVoiceMode(env) !== "embedded") return undefined;
  return { relay: new IoRelay(parseIoUrl(env.IO_URL)) };
}
