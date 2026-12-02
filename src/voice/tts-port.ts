import type { VoiceSettings } from "./settings.js";
import { voiceEndpoint, voiceProbe } from "./voice-endpoint.js";

export function createVoicevoxPort(fetcher: typeof fetch = fetch) {
  return {
    available: (settings: VoiceSettings) => voiceProbe(voiceEndpoint(settings.voicevox?.url, "version"), fetcher),
    async speak(say: string, settings: VoiceSettings): Promise<string | undefined> {
      const configured = settings.voicevox;
      if (!configured) return undefined;
      const query = voiceEndpoint(configured.url, "audio_query");
      const synthesis = voiceEndpoint(configured.url, "synthesis");
      if (!query || !synthesis) return undefined;
      query.searchParams.set("text", say);
      for (const url of [query, synthesis]) url.searchParams.set("speaker", String(configured.speaker));
      const options = { method: "POST", redirect: "error", signal: AbortSignal.timeout(5000) } as const;
      try {
        const audioQuery = await fetcher(query, options);
        if (!audioQuery.ok) {
          await audioQuery.body?.cancel();
          return undefined;
        }
        const audio = await fetcher(synthesis, {
          ...options, headers: { "content-type": "application/json" }, body: await audioQuery.text(),
        });
        if (!audio.ok) {
          await audio.body?.cancel();
          return undefined;
        }
        return Buffer.from(await audio.arrayBuffer()).toString("base64");
      } catch {
        return undefined; // Keep the spoken text available to browser synthesis.
      }
    },
  };
}
