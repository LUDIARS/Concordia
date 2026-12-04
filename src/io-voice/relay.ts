/**
 * Io (音声 AI バディ) への HTTP / WebSocket adapter。
 *
 * Cc は耳と口だけを持ち、判断はすべて Io が行う。ここは届いたものを Io へ渡し、Io の答えを返すだけ。
 * 音声・文字起こしを保存もログもしない (CC-VOICE-INV-02)。
 *
 * @implements spec/feature/voice-buddy.md §構成
 */
import WebSocket from "ws";

export interface IoReply {
  status: number;
  body: unknown;
}

const TIMEOUT_MS = 5_000;
const MAX_RESPONSE_BYTES = 256 * 1024;
/** Io は読み上げ音声を base64 で送る。読み上げ 1 回分 (最大 2 分) が収まる大きさ。 */
export const IO_EVENT_MAX_BYTES = 32 * 1024 * 1024;

export class IoRelay {
  constructor(
    private readonly base: string | null,
    private readonly fetcher: typeof fetch = fetch,
    private readonly connect: (url: string) => WebSocket = url => new WebSocket(url, { maxPayload: IO_EVENT_MAX_BYTES }),
  ) {}

  get configured(): boolean {
    return this.base !== null;
  }

  utterance(id: string, wav: Uint8Array<ArrayBuffer>): Promise<IoReply> {
    return this.send("/v1/buddy/utterances", {
      method: "POST",
      headers: { "content-type": "audio/wav", "x-io-utterance-id": id },
      body: wav,
    });
  }

  played(id: string): Promise<IoReply> {
    return this.send(`/v1/buddy/speech/${encodeURIComponent(id)}/played`, { method: "POST" });
  }

  cancel(id: string): Promise<IoReply> {
    return this.send(`/v1/buddy/proposals/${encodeURIComponent(id)}/cancel`, { method: "POST" });
  }

  status(): Promise<IoReply> {
    return this.send("/v1/status", { method: "GET" });
  }

  /** Io の状態配信 (WS /v1/buddy/events) を 1 本開く。購読者の数が Io の「声の入口がある」判定になる。 */
  events(): WebSocket | null {
    if (!this.base) return null;
    return this.connect(`${this.base.replace(/^http/, "ws")}/v1/buddy/events`);
  }

  private async send(path: string, init: RequestInit): Promise<IoReply> {
    if (!this.base) return { status: 503, body: { error: "io_unconfigured" } };
    try {
      const response = await this.fetcher(`${this.base}${path}`, { ...init, signal: AbortSignal.timeout(TIMEOUT_MS) });
      if (response.status === 204) return { status: 204, body: null };
      const text = await response.text();
      if (text.length > MAX_RESPONSE_BYTES) return { status: 502, body: { error: "io_response_too_large" } };
      let body: unknown;
      try {
        body = text ? JSON.parse(text) : null;
      } catch {
        return { status: 502, body: { error: "io_invalid_response" } };
      }
      return { status: response.status, body };
    } catch {
      return { status: 502, body: { error: "io_unreachable" } };
    }
  }
}
