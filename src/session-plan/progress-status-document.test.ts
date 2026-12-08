import { describe, expect, it } from "vitest";
import type { WorkPhaseView } from "../work/session-work-phase.js";
import { buildProgressStatusDocument } from "./progress-status-document.js";

const PHASE: WorkPhaseView = {
  phase: "implementation",
  revision: 2,
  design_summary: "Discord には出さない",
  reason: "neco の指示",
  approval_reference: "2026-12-08",
  updated_at: 10,
};

describe("buildProgressStatusDocument", () => {
  it("projects the saved plan and work phase into one JSON document", () => {
    const doc = buildProgressStatusDocument({
      desktop_plan: {
        phase: "working",
        steps: [{ content: "調べる", status: "in_progress" }, { content: "直す", status: "pending" }],
        summary: null,
        updated_at: 100,
        status: "ignored",
      },
    }, PHASE);
    expect(doc).toEqual({
      kind: "progress_status",
      plan: {
        phase: "working",
        status: "作業中 (1/2): 調べる",
        steps: [{ content: "調べる", status: "in_progress" }, { content: "直す", status: "pending" }],
        summary: null,
        updated_at: 100,
      },
      work_phase: {
        phase: "implementation",
        label: "実装",
        revision: 2,
        design_summary: "Discord には出さない",
        reason: "neco の指示",
        approval_reference: "2026-12-08",
        updated_at: 10,
      },
    });
  });

  it("keeps a missing or broken plan empty and still reports the work phase", () => {
    expect(buildProgressStatusDocument(null, { ...PHASE, phase: "unknown" }).plan).toBeNull();
    expect(buildProgressStatusDocument({ desktop_plan: { steps: "broken" } }, PHASE).plan).toBeNull();
    expect(buildProgressStatusDocument(null, { ...PHASE, phase: "unknown" }).work_phase.label).toBe("未確認");
  });
});
