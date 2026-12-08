// @vitest-environment jsdom
import { createRoot } from "react-dom/client";
import { act } from "react";
import { describe, expect, it } from "vitest";
import type { ProgressStatusDocument, SessionEvent } from "../../api.js";
import { progressStatusFromEvents } from "../session-detail/SessionModals.js";
import { ProgressStatusPanel } from "./ProgressStatusPanel.js";

const doc: ProgressStatusDocument = {
  kind: "progress_status",
  plan: {
    phase: "working",
    status: "作業中 (1/2): 調べる",
    steps: [{ content: "調べる", status: "in_progress" }, { content: "直す", status: "pending" }],
    summary: null,
    updated_at: 1,
  },
  work_phase: {
    phase: "implementation",
    label: "実装",
    revision: 1,
    design_summary: "Discord には出さない",
    reason: "neco",
    approval_reference: "2026-12-08",
    updated_at: 1,
  },
};

describe("ProgressStatusPanel", () => {
  it("renders the progress JSON on the session screen", async () => {
    const host = document.createElement("div");
    const root = createRoot(host);
    await act(async () => { root.render(<ProgressStatusPanel value={doc} />); });
    expect(host.textContent).toContain("作業段階: 実装");
    expect(host.textContent).toContain("作業中 (1/2): 調べる");
    expect(host.textContent).toContain("調べる");
    expect(host.querySelector("[data-status='in_progress']")?.textContent).toContain("調べる");
    await act(async () => { root.unmount(); });
  });

  it("renders nothing when the document is absent", async () => {
    const host = document.createElement("div");
    const root = createRoot(host);
    await act(async () => { root.render(<ProgressStatusPanel value={null} />); });
    expect(host.textContent).toBe("");
    await act(async () => { root.unmount(); });
  });
});

describe("progressStatusFromEvents", () => {
  const older: ProgressStatusDocument = {
    ...doc,
    plan: doc.plan ? { ...doc.plan, status: "古い" } : null,
  };

  function event(id: number, ts: number, payload: unknown, kind = "progress_status"): SessionEvent {
    return { id, ts, kind, payload };
  }

  it("keeps the newest progress_status payload when the list is newest-first", () => {
    const events = [event(2, 20, doc), event(1, 10, older), event(9, 30, { question: "まだ出す" }, "pending_question")];
    expect(progressStatusFromEvents(events)?.plan?.status).toBe("作業中 (1/2): 調べる");
  });

  it("keeps the higher id when timestamps match", () => {
    expect(progressStatusFromEvents([event(4, 10, older), event(8, 10, doc)])?.plan?.status).toBe("作業中 (1/2): 調べる");
    expect(progressStatusFromEvents([event(8, 10, doc), event(4, 10, older)])?.plan?.status).toBe("作業中 (1/2): 調べる");
  });

  it("returns null when the log has no progress event", () => {
    expect(progressStatusFromEvents([event(1, 1, { question_id: 1, question: "続ける?" }, "pending_question")])).toBeNull();
  });
});
