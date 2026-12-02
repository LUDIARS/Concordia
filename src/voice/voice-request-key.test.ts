import { expect, it } from "vitest";
import { originOfRequestKey } from "../desk/desk-request-policy.js";
import { isVoiceRequest, voiceRequestKey } from "./voice-request-key.js";

it("derives a canonical Web desk request key and recognizes only voice keys with UUIDs", () => {
  const id = "A3CEE002-8E56-43FF-BE4A-40567EC42A04";
  const key = voiceRequestKey(id);
  expect(key).toBe(`web:voice-${id.toLowerCase()}`);
  expect(originOfRequestKey(key ?? "")).toBe("web");
  expect(isVoiceRequest(key ?? "")).toBe(true);
  expect(isVoiceRequest("web:voice-other")).toBe(false);
  expect(voiceRequestKey("invalid")).toBeNull();
});
