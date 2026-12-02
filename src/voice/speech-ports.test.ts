import { expect, it, vi } from "vitest";
import { createWhisperPort } from "./stt-port.js";
import { createVoicevoxPort } from "./tts-port.js";

it("sends WAV as multipart only to the configured Whisper endpoint", async () => {
  const fetcher = vi.fn<typeof fetch>().mockResolvedValue(new Response(JSON.stringify({ text: "Cc、状況は？" })));
  const port = createWhisperPort("http://127.0.0.1:9000/", fetcher);
  expect(await port.transcribe(new Uint8Array([1, 2]))).toBe("Cc、状況は？");
  const [endpoint, options] = fetcher.mock.calls[0] ?? [];
  expect(String(endpoint)).toBe("http://127.0.0.1:9000/inference");
  expect(options?.redirect).toBe("error");
  const form = options?.body as FormData;
  expect(form.get("response_format")).toBe("json");
  expect(form.get("language")).toBe("ja");
  const wav = form.get("file") as File;
  expect(wav.type).toBe("audio/wav");
  expect(new Uint8Array(await wav.arrayBuffer())).toEqual(new Uint8Array([1, 2]));
  expect(createWhisperPort(undefined, fetcher).configured).toBe(false);
  expect(fetcher).toHaveBeenCalledTimes(1);
});

it("sends spoken text to VOICEVOX only when configured and returns its synthesized WAV", async () => {
  const fetcher = vi.fn<typeof fetch>()
    .mockResolvedValueOnce(new Response('{"query":"value"}'))
    .mockResolvedValueOnce(new Response(new Uint8Array([1, 2])));
  const port = createVoicevoxPort(fetcher);
  const settings = { enabled: true, wakePhrases: ["Cc"], confirmMs: 5000, followupMs: 30_000 };
  expect(await port.speak("はい。", settings)).toBeUndefined();
  expect(fetcher).not.toHaveBeenCalled();
  expect(await port.speak("はい。", { ...settings, voicevox: { url: "http://localhost:9000", speaker: 0 } })).toBe("AQI=");
  expect(String(fetcher.mock.calls[0]?.[0])).toContain("/audio_query?text=");
  expect(String(fetcher.mock.calls[1]?.[0])).toBe("http://localhost:9000/synthesis?speaker=0");
  expect(fetcher.mock.calls[1]?.[1]?.body).toBe('{"query":"value"}');
});
