import { describe, expect, it } from "vitest";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { SessionRow } from "../shared/types.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { claimHumanResponseConfirmation, isWaitingForHumanResponse, parseRelayHumanSource, startHumanResponseConfirmation, recoverLegacyNudgeConfirmations } from "./human-response-confirmation.js";
import { checkResidual } from "../taskflow/residual-blackbox.js";
import type { TaskMdStore } from "../taskflow/md-store.js";
import { startPhaseCompaction } from "./phase-compaction.js";

function harness() {
  const row = { id: "session", status: "active", metadata: "{}", repo_path: "/repo" } as SessionRow;
  const events: object[] = [];
  const repo = {
    transaction(run: (tx: unknown) => unknown) { return run(this); },
    findSession: () => row,
    findAllActive: () => [row],
    updateMetadata: (_id: string, update: (metadata: Record<string,unknown>) => Record<string,unknown>) => {
      row.metadata = JSON.stringify(update(JSON.parse(row.metadata ?? "{}")));
    },
    // Mirrors SessionsRepo.mergeMetadata: an unparseable blob is replaced, not thrown on.
    mergeMetadata: (_id: string, patch: object) => {
      let current: object = {};
      try { current = JSON.parse(row.metadata ?? "{}") as object; } catch { current = {}; }
      row.metadata = JSON.stringify({ ...current, ...patch });
    },
    appendEvent: (event: object) => { events.push(event); },
  } as unknown as SessionsRepo;
  return { row, repo, events };
}

describe("human response confirmation", () => {
  it("recovers only attributed legacy nudges and preserves ambiguous genuine waits", async () => {
    const h = harness();
    h.row.metadata = JSON.stringify({human_response_confirmation:true});
    await recoverLegacyNudgeConfirmations(h.repo);
    expect(await isWaitingForHumanResponse(h.repo,"session")).toBe(true);
    h.row.metadata = JSON.stringify({human_response_confirmation:true,human_response_confirmation_source:"auto:stall-nudge"});
    await recoverLegacyNudgeConfirmations(h.repo);
    expect(await isWaitingForHumanResponse(h.repo,"session")).toBe(false);
  });
  it("keeps the latch across listener restart and AI/automatic output, then reopens on human input", async () => {
    const h = harness();
    let watch = startHumanResponseConfirmation(h.repo);
    try {
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
      watch.stop();
      watch = startHumanResponseConfirmation(h.repo);
      eventBus.emit({ type: "session.event", session_id: "session", kind: "final_answer", ts: 1 } as ConcordiaEvent);
      eventBus.emit({ type: "session.inject", target_session_id: "session", source: "revisor", text: "Test OK", ts: 2 });
      eventBus.emit({ type: "transcript.frame", target_session_id: "session", kind: "text", payload: { role: "user", text: "automated prompt" }, ts: 3 } as ConcordiaEvent);
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(false);
      eventBus.emit({ type: "session.inject", target_session_id: "session", source: "discord:human:channel:message", text: "continue", ts: 4 });
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(false);
      eventBus.emit({ type: "question.answered", target_session_id: "session", question_id: 1, answer_index: 0, answer_text: "continue", ts: 5 });
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
    } finally { watch.stop(); }
  });

  it("reopens on a parent relay in the canonical relay-human source, never on free-form relay text", async () => {
    expect(parseRelayHumanSource("relay-human:lictor-24e68c85:neco")).toEqual({ parentSessionId: "lictor-24e68c85", label: "neco" });
    expect(parseRelayHumanSource("relay-human:lictor-24e68c85")).toEqual({ parentSessionId: "lictor-24e68c85", label: null });
    expect(parseRelayHumanSource("relay-human:")).toBeNull();
    expect(parseRelayHumanSource("neco (親 lictor-24e68c85 経由)")).toBeNull();
    const h = harness();
    const watch = startHumanResponseConfirmation(h.repo);
    try {
      expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
      eventBus.emit({ type: "session.inject", target_session_id: "session", source: "neco (親 lictor-24e68c85 経由)", text: "続けて", ts: 1 });
      expect(await isWaitingForHumanResponse(h.repo, "session")).toBe(true);
      eventBus.emit({ type: "session.inject", target_session_id: "session", source: "relay-human:lictor-24e68c85:neco", text: "続けて", ts: 2 });
      expect(await isWaitingForHumanResponse(h.repo, "session")).toBe(false);
    } finally { watch.stop(); }
  });

  it("stamps the claim time and drops the previous cycle's activity baseline", async () => {
    const h = harness();
    h.row.metadata = JSON.stringify({ human_response_confirmation_baseline: { head: "old", prs: [] } });
    expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
    const metadata = JSON.parse(h.row.metadata ?? "{}") as Record<string, unknown>;
    expect(typeof metadata.human_response_confirmation_at).toBe("number");
    expect(metadata.human_response_confirmation_baseline).toBeNull();
  });

  it("coalesces repeated residual checks and emits no new phase event while waiting", async () => {
    const h = harness();
    const observed: ConcordiaEvent[] = [];
    const stop = eventBus.subscribe((event) => observed.push(event));
    const input = { sessionId: "session", sessions: h.repo, store: { findForProject: async () => [] } as unknown as TaskMdStore };
    try {
      expect(await Promise.all([checkResidual(input), checkResidual(input)])).toEqual(["decompose", "waiting"]);
      expect(await checkResidual(input)).toBe("waiting");
      expect(observed.filter((event) => event.type === "taskflow.residual_checked")).toHaveLength(1);
      expect(h.events).toHaveLength(1);
    } finally { stop(); }
  });

  it("pending questions suppress both decomposition and its phase handoff without claiming", async () => {
    const h = harness();
    const input = { sessionId: "session", sessions: h.repo, store: { findForProject: async () => [] } as unknown as TaskMdStore, hasPendingQuestion: async () => true };
    expect(await checkResidual(input)).toBe("waiting");
    expect(h.events).toHaveLength(0);
    expect(await claimHumanResponseConfirmation(h.repo, "session")).toBe(true);
  });

  it("treats unreadable metadata as not waiting instead of throwing at the caller", async () => {
    const h = harness();
    h.row.metadata = "{not json";
    // The stalled-session sweep calls this per active session; a throw here would
    // abort the whole pass and starve every later session of its confirmation.
    await claimHumanResponseConfirmation(h.repo, "session"); // 例外を投げずに終わること
    expect(await isWaitingForHumanResponse(h.repo, "session")).toBe(true);
  });

  it("a no-action residual result does not inject a phase handoff", () => {
    const h = harness();
    const phase = startPhaseCompaction({ sessions: h.repo });
    try {
      eventBus.emit({ type: "taskflow.residual_checked", session_id: "session", outcome: "none", pending_count: 0, ts: 1 });
      expect(h.events).toHaveLength(0);
    } finally { phase.stop(); }
  });
});
