import { voiceEndpoint, voiceProbe } from "./voice-endpoint.js";

export function createWhisperPort(url: string | undefined, fetcher: typeof fetch = fetch) {
  const endpoint = voiceEndpoint(url, "inference");
  return {
    configured: Boolean(endpoint),
    // Ludellus declares the Whisper root as its readiness endpoint.
    available: () => voiceProbe(voiceEndpoint(url, ""), fetcher),
    async transcribe(wav: Uint8Array): Promise<string> {
      if (!endpoint) throw new Error("voice_stt_unconfigured");
      const form = new FormData();
      form.set("file", new Blob([Uint8Array.from(wav)], { type: "audio/wav" }), "utterance.wav");
      form.set("response_format", "json");
      form.set("language", "ja");
      const response = await fetcher(endpoint, {
        method: "POST", body: form, redirect: "error", signal: AbortSignal.timeout(15_000),
      });
      if (!response.ok) throw new Error("voice_stt_failed");
      const data: unknown = await response.json();
      if (!data || typeof data !== "object" || !("text" in data) || typeof data.text !== "string") {
        throw new Error("voice_stt_invalid_response");
      }
      return data.text.slice(0, 4_000);
    },
  };
}
