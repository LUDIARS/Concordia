import { expect, it, vi } from "vitest";
import { parseIoUrl, readIoVoiceMode } from "./config.js";
import { acceptIoEvent } from "./event-policy.js";
import { IoRelay } from "./relay.js";
import { createIoVoiceRuntime } from "./runtime.js";

const UUID = "a3cee002-8e56-43ff-be4a-40567ec42a04";

it("is off unless explicitly embedded", () => {
  expect(readIoVoiceMode({})).toBe("off");
  expect(readIoVoiceMode({ CONCORDIA_IO_VOICE_MODE: "worker" })).toBe("off");
  expect(readIoVoiceMode({ CONCORDIA_IO_VOICE_MODE: " Embedded " })).toBe("embedded");
});

it("builds nothing while off and still answers 503 when embedded without IO_URL", async () => {
  expect(createIoVoiceRuntime({})).toBeUndefined();
  const runtime = createIoVoiceRuntime({ CONCORDIA_IO_VOICE_MODE: "embedded" });
  expect(await runtime?.relay.status()).toEqual({ status: 503, body: { error: "io_unconfigured" } });
});

it("accepts only a loopback http origin for Io", () => {
  expect(parseIoUrl("http://127.0.0.1:4520")).toBe("http://127.0.0.1:4520");
  expect(parseIoUrl("http://localhost:4520/")).toBe("http://localhost:4520");
  expect(parseIoUrl("http://192.0.2.1:4520")).toBeNull();
  expect(parseIoUrl("https://127.0.0.1:4520")).toBeNull();
  expect(parseIoUrl("http://127.0.0.1:4520/v1")).toBeNull();
  expect(parseIoUrl("http://user:pw@127.0.0.1:4520")).toBeNull();
  expect(parseIoUrl(undefined)).toBeNull();
});

it("passes only avatar and speech events with the expected shape", () => {
  expect(acceptIoEvent(JSON.stringify({ type: "avatar", state: "thinking", awake: true })))
    .toEqual({ type: "avatar", state: "thinking", awake: true });
  expect(acceptIoEvent(JSON.stringify({ type: "avatar", state: "dancing" }))).toBeNull();
  expect(acceptIoEvent(JSON.stringify({ type: "speech", id: UUID.toUpperCase(), wav: "UklGRg==" })))
    .toEqual({ type: "speech", id: UUID, wav: "UklGRg==" });
  expect(acceptIoEvent(JSON.stringify({ type: "speech", id: "x", wav: "UklGRg==" }))).toBeNull();
  expect(acceptIoEvent(JSON.stringify({ type: "speech", id: UUID, wav: "<script>" }))).toBeNull();
  expect(acceptIoEvent("not json")).toBeNull();
});

it("relays to Io with the utterance headers and maps transport failures", async () => {
  const fetcher = vi.fn(async (_url: string | URL | Request, _init?: RequestInit) =>
    new Response(JSON.stringify({ state: "queued" }), { status: 202 }));
  const relay = new IoRelay("http://127.0.0.1:4520", fetcher as unknown as typeof fetch);
  expect(await relay.utterance(UUID, new Uint8Array([1]))).toEqual({ status: 202, body: { state: "queued" } });
  const [url, init] = fetcher.mock.calls[0]!;
  expect(url).toBe("http://127.0.0.1:4520/v1/buddy/utterances");
  expect(init?.headers).toEqual({ "content-type": "audio/wav", "x-io-utterance-id": UUID });

  const down = new IoRelay("http://127.0.0.1:4520", (async () => { throw new Error("refused"); }) as unknown as typeof fetch);
  expect(await down.status()).toEqual({ status: 502, body: { error: "io_unreachable" } });
  expect(await new IoRelay(null).played(UUID)).toEqual({ status: 503, body: { error: "io_unconfigured" } });
  expect(new IoRelay(null).events()).toBeNull();
});

it("opens the Io event stream on the ws scheme", () => {
  const connect = vi.fn(() => ({}) as never);
  new IoRelay("http://127.0.0.1:4520", fetch, connect).events();
  expect(connect).toHaveBeenCalledWith("ws://127.0.0.1:4520/v1/buddy/events");
});
