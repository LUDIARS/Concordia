import { Hono } from "hono";
import { expect, it, vi } from "vitest";
import { registerRelayRoutes } from "./relay.js";
import type { SessionsApiDeps } from "./deps.js";

it.each([
  { kind: "text", sourcePhase: undefined, phase: "commentary" },
  { kind: "text", sourcePhase: "commentary", phase: "commentary" },
  { kind: "text", sourcePhase: "final_answer", phase: "final_answer" },
  { kind: "summary", sourcePhase: undefined, phase: "final_answer" },
  { kind: "thinking", sourcePhase: undefined, phase: "commentary" },
  { kind: "tool-result", sourcePhase: undefined, phase: "commentary" },
  { kind: "image", sourcePhase: undefined, phase: "commentary" },
])(
  "replaces blocked $kind ($sourcePhase) before storage and projection with a $phase refusal",
  async ({ kind, sourcePhase, phase }) => {
    const check = vi.fn(async () => ({ blocked: true, reason: "confidential_data" as const, penaltyEligible: true }));
    const insert = vi.fn(() => true);
    const project = vi.fn();
    const app = new Hono();
    registerRelayRoutes(app, { repo: { findSession: () => ({ id: "s", status: "ended" }) },
      consultationSafety: { check }, transcriptLogs: { insert },
      channelDirectory: { findSessionChannel: () => null }, projectSessionEvent: project } as unknown as SessionsApiDeps);
    const response = await app.request("/s/transcript-frame", { method: "POST", headers: { "content-type": "application/json" },
      body: JSON.stringify({ seq: 1, kind,
        payload: { role: "assistant", text: "private-content", data: "private-content", phase: sourcePhase } }) });
    expect(response.status).toBe(200);
    expect(check).toHaveBeenCalledOnce();
    expect(insert).toHaveBeenCalledWith(expect.objectContaining({ kind: "text",
      payload: expect.objectContaining({ text: expect.stringContaining("表示できません"), phase }) }));
    expect(project).toHaveBeenCalledWith(expect.objectContaining({ payload: expect.objectContaining({ phase }) }));
    expect(JSON.stringify(insert.mock.calls)).not.toContain("private-content");
    expect(JSON.stringify(project.mock.calls)).not.toContain("private-content");
  });
