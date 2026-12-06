import { describe, expect, it } from "vitest";
import { withAiDisplayTag } from "./ai-disclosure.js";

describe("AI の表示", () => {
  it("prefixes the AI tag once", () => {
    expect(withAiDisplayTag("Opus 5.5")).toBe("[AI] Opus 5.5");
    expect(withAiDisplayTag("[AI] Opus 5.5")).toBe("[AI] Opus 5.5");
  });
});
