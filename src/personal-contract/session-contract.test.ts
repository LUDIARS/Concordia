import { describe, expect, it } from "vitest";
import { sessionRunsOnPersonalContract } from "./session-contract.js";

describe("sessionRunsOnPersonalContract", () => {
  it("treats CLI sessions and unknown targets as personal contract (fail-closed)", () => {
    expect(sessionRunsOnPersonalContract(null)).toBe(true);
    expect(sessionRunsOnPersonalContract(undefined)).toBe(true);
    expect(sessionRunsOnPersonalContract({ provider: "claude-code", metadata: null })).toBe(true);
    expect(sessionRunsOnPersonalContract({ provider: "claude-code", metadata: "{broken" })).toBe(true);
    expect(sessionRunsOnPersonalContract({ provider: "claude-code", metadata: JSON.stringify({ account: "personal" }) })).toBe(true);
  });

  it("excludes consult-api sessions and sessions Cc marked as a separate account", () => {
    expect(sessionRunsOnPersonalContract({ provider: "consult-api", metadata: null })).toBe(false);
    expect(sessionRunsOnPersonalContract({ provider: "claude-code", metadata: JSON.stringify({ account: "separate" }) })).toBe(false);
  });
});
