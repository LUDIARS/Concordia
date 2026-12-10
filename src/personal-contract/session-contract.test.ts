import { describe, expect, it } from "vitest";
import { sessionExemptFromInjectGate, sessionRunsOnPersonalContract } from "./session-contract.js";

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

describe("sessionExemptFromInjectGate", () => {
  const lictor = (extra: Record<string, unknown> = {}) => JSON.stringify({ wrapped_by: "lictor", ...extra });

  it("exempts Lictor-connected sessions (wrap and Remote Control attach)", () => {
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: lictor() })).toBe(true);
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: lictor({ lictor_mode: "attach" }) })).toBe(true);
  });

  it("keeps exempting sessions that are not on the personal contract", () => {
    expect(sessionExemptFromInjectGate({ provider: "consult-api", metadata: null })).toBe(true);
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: JSON.stringify({ account: "separate" }) })).toBe(true);
  });

  it("gates personal-contract sessions without Lictor and unknown targets (fail-closed)", () => {
    expect(sessionExemptFromInjectGate(null)).toBe(false);
    expect(sessionExemptFromInjectGate(undefined)).toBe(false);
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: null })).toBe(false);
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: "{broken" })).toBe(false);
    expect(sessionExemptFromInjectGate({ provider: "claude-code", metadata: JSON.stringify({ wrapped_by: "other" }) })).toBe(false);
  });
});
