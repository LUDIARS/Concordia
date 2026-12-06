import { describe, expect, it } from "vitest";
import { REACTION_HEADLESS_SUSPENDED, suspendedReactionHeadless } from "./reaction-workflow-headless-gate.js";

describe("suspendedReactionHeadless", () => {
  it("never launches and explains why the headless reaction workflow is suspended", async () => {
    const result = await suspendedReactionHeadless();
    expect(result).toMatchObject({ ok: false, stdout: "", exit_code: null });
    expect(result.stderr.startsWith(REACTION_HEADLESS_SUSPENDED)).toBe(true);
    expect(result.stderr).toContain("個人のログインでは動かしません");
  });
});
