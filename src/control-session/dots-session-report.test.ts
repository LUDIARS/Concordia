import { describe, expect, it, vi } from "vitest";
import {
  DOTS_REPORT_DEFAULT_INTERVAL_MINUTES,
  DOTS_REPORT_PARAMS_MAX_BYTES,
  DOTS_REPORT_STATE_KEY,
  buildDotsReportParams,
  decideDotsReport,
  normalizeReportInterval,
  readDotsReportState,
  renderDotsReportTitle,
  reportDedupeKey,
  toObservedState,
} from "./dots-session-report.js";
import { createDotsReportDispatch, type DotsReportDispatchPorts } from "./dots-session-report-dispatch.js";
import type { SessionWithProgress } from "./session-progress-view.js";

// 2027-01-15T03:12:30Z = 2027-01-15 12:12:30 JST
const NOW = Date.UTC(2027, 0, 15, 3, 12, 30);

function row(id: string, patch: Partial<SessionWithProgress> = {}): SessionWithProgress {
  return {
    session_id: id, project: "Cc", branch: "feat/x", followup_state: null, fingerprint: null, unchanged_count: 0,
    current_task: "設計書を直す\n詳細は省略", side_summary: "会話の要約は報告に入れない", side_reported_at: null,
    last_activity_at: Math.floor(NOW / 1000) - 600, last_skip_reason: null, updated_at: Math.floor(NOW / 1000) - 60,
    digested_fingerprint: null, status: "working", status_reason: "ツールが動いている", classified_at: null,
    nudge_count: 0, nudge_last_at: null, link: "https://discord.com/channels/1/2/3",
    plan: {
      steps: [{ text: "調べる", status: "completed" }, { text: "直す", status: "in_progress" }, { text: "確かめる", status: "pending" }],
      desktop_plan_status: null,
      work_phase: { phase: "implementation", label: "実装", design_summary: "" },
    },
    progress: {
      steps_completed: 1, steps_total: 3, followup_rate: 40,
      tasks: { state: "ok", items: [{ reference: "actio:abc", status: "doing", state: "current" }] },
    },
    ...patch,
  } as SessionWithProgress;
}

describe("dots への定期報告の判定 (CC-CTL-INV-11)", () => {
  it("does not register while disabled", () => {
    expect(decideDotsReport({ enabled: false, state: { instruction_id: null, registered_at: null }, nowMs: NOW, intervalMinutes: 60 }))
      .toEqual({ kind: "skip", reason: "disabled" });
  });

  it("waits for the interval since the last report, and treats a clock that went back as due", () => {
    const state = { instruction_id: "i1", registered_at: NOW - 59 * 60_000 };
    expect(decideDotsReport({ enabled: true, state, nowMs: NOW, intervalMinutes: 60 })).toEqual({ kind: "skip", reason: "not_due" });
    expect(decideDotsReport({ enabled: true, state: { ...state, registered_at: NOW - 60 * 60_000 }, nowMs: NOW, intervalMinutes: 60 }).kind).toBe("register");
    expect(decideDotsReport({ enabled: true, state: { ...state, registered_at: NOW + 60_000 }, nowMs: NOW, intervalMinutes: 60 }).kind).toBe("register");
  });

  it("keys a report by the JST interval bucket", () => {
    expect(reportDedupeKey(NOW, 60)).toBe("control-report:2027-01-15T12:00+09:00");
    expect(reportDedupeKey(NOW, 10)).toBe("control-report:2027-01-15T12:10+09:00");
  });

  it("falls back to 60 minutes for an out-of-range interval", () => {
    expect(normalizeReportInterval(5)).toBe(DOTS_REPORT_DEFAULT_INTERVAL_MINUTES);
    expect(normalizeReportInterval(2000)).toBe(DOTS_REPORT_DEFAULT_INTERVAL_MINUTES);
    expect(normalizeReportInterval(30)).toBe(30);
  });

  it("reads a broken state as never reported", () => {
    expect(readDotsReportState("{oops")).toEqual({ instruction_id: null, registered_at: null });
    expect(readDotsReportState(JSON.stringify({ instruction_id: "a", registered_at: 5 }))).toEqual({ instruction_id: "a", registered_at: 5 });
  });
});

describe("報告の中身は DUET.md の観測の項目だけ (CC-CTL-INV-11)", () => {
  const providers = new Map([["w", "claude-code"], ["h", "codex-cli"], ["s", "consult-api"]]);

  it("maps Cc sessions to observations, attention first", () => {
    const params = buildDotsReportParams({
      rows: [row("w"), row("h", { status: "human_wait" }), row("s", { status: "stalled", last_activity_at: Math.floor(NOW / 1000) - 7200, classified_at: Math.floor(NOW / 1000) })],
      providers, nowMs: NOW, dedupeKey: "control-report:k",
    });
    expect(params.observations.map((o) => o.nativeSessionId)).toEqual(["s", "h", "w"]);
    expect(params.counts).toEqual({ active: 1, idle: 1, waiting: 1, ended: 0, archived: 0, unknown: 0 });
    expect(params.snapshot).toEqual({ snapshotId: "control-report:k", source: "cc", complete: true, count: 3, total: 3, observedAt: "2027-01-15T03:12:30Z" });
    expect(params.observations[0]).toEqual({
      schemaVersion: 1, eventId: `cc:s:${Math.floor(NOW / 1000)}`, source: "cc", provider: "consult-api", environment: "unknown",
      nativeSessionId: "s", observedAt: "2027-01-15T03:12:30Z", revision: Math.floor(NOW / 1000), state: "idle", lictor: "unknown",
      ccSessionId: "s", projectKey: "Cc", taskKeys: ["actio:abc"],
    });
    expect(params.observations[2]).toMatchObject({ provider: "claude-code", environment: "pc", state: "active", revision: Math.floor(NOW / 1000) - 60 });
  });

  it("carries no free text, host, branch or link", () => {
    const text = JSON.stringify(buildDotsReportParams({ rows: [row("w")], providers, nowMs: NOW, dedupeKey: "control-report:k" }));
    for (const banned of ["会話の要約", "設計書を直す", "ツールが動いている", "feat/x", "discord.com", "直す"]) expect(text).not.toContain(banned);
  });

  it("maps every Cc status to a DUET.md state", () => {
    expect(toObservedState("working")).toBe("active");
    expect(toObservedState("human_wait")).toBe("waiting");
    expect(toObservedState("awaiting_result")).toBe("waiting");
    expect(toObservedState("end_candidate")).toBe("idle");
    expect(toObservedState("stalled")).toBe("idle");
    expect(toObservedState("unresponsive")).toBe("idle");
    expect(toObservedState(null)).toBe("unknown");
  });

  it("drops observations from the end to fit the byte limit and marks the snapshot incomplete", () => {
    const rows = Array.from({ length: 200 }, (_, i) => row(`session-${String(i).padStart(4, "0")}-${"x".repeat(20)}`));
    const params = buildDotsReportParams({ rows, providers: new Map(), nowMs: NOW, dedupeKey: "control-report:k" });
    expect(Buffer.byteLength(JSON.stringify(params), "utf8")).toBeLessThanOrEqual(DOTS_REPORT_PARAMS_MAX_BYTES);
    expect(params.truncated).toBeGreaterThan(0);
    expect(params.snapshot).toMatchObject({ complete: false, total: 200, count: params.observations.length });
    expect(params.truncated).toBe(200 - params.observations.length);
  });

  it("leaves out unreadable task links and an unknown provider", () => {
    const params = buildDotsReportParams({
      rows: [row("u", { status: null, progress: { steps_completed: 0, steps_total: 0, followup_rate: null, tasks: { state: "unavailable" } } })],
      providers: new Map(), nowMs: NOW, dedupeKey: "control-report:k",
    });
    expect(params.observations[0]).toMatchObject({ state: "unknown", provider: "unknown", environment: "unknown" });
    expect(params.observations[0]).not.toHaveProperty("taskKeys");
  });

  it("titles a report with the count needing attention", () => {
    expect(renderDotsReportTitle([{ status: "stalled" }, { status: "human_wait" }, { status: "working" }])).toBe("動いているセッションの定期報告 (3 件、手当てが要る 2 件)");
    expect(renderDotsReportTitle([])).toBe("動いているセッションの定期報告 (0 件)");
  });
});

function ports(patch: Partial<DotsReportDispatchPorts> = {}) {
  const store = new Map<string, string>();
  const base: DotsReportDispatchPorts = {
    isEnabled: () => true,
    intervalMinutes: () => 60,
    sessions: async () => [row("a")],
    providers: async () => new Map([["a", "claude-code"]]),
    state: { get: (key) => store.get(key) ?? null, set: async (key, value) => { store.set(key, value); } },
    registerOnce: vi.fn(async () => ({ kind: "registered" as const, id: "new" })),
    listUnreceivedBefore: vi.fn(async () => [{ id: "old1" }, { id: "old2" }]),
    closeUnreceived: vi.fn(async (id: string) => id === "old1"),
    now: () => NOW,
    log: { info: () => {}, warn: () => {} },
    ...patch,
  };
  return { base, store };
}

describe("定期報告の登録 (CC-CTL-INV-11 / CC-CTL-INV-12)", () => {
  it("closes unreceived older reports, then registers the latest as notify_only to dots", async () => {
    const { base, store } = ports();
    const result = await createDotsReportDispatch(base).tick();
    expect(result).toEqual({ kind: "registered", id: "new", sessions: 1, truncated: 0, closed: 1 });
    expect(base.listUnreceivedBefore).toHaveBeenCalledWith("control-report:", expect.any(Date));
    expect(base.closeUnreceived).toHaveBeenCalledTimes(2);
    const input = vi.mocked(base.registerOnce).mock.calls[0]![0];
    expect(input).toMatchObject({ agent: "dots", type: "notify_only", dedupeKey: "control-report:2027-01-15T12:00+09:00" });
    expect(input.params.dedupe_key).toBe(input.dedupeKey);
    expect(input.params).toMatchObject({ kind: "session_observations", schemaVersion: 1 });
    expect(input.body.length).toBeLessThanOrEqual(4000);
    expect(input.title.length).toBeLessThanOrEqual(200);
    expect(JSON.parse(store.get(DOTS_REPORT_STATE_KEY)!)).toEqual({ instruction_id: "new", registered_at: NOW });
  });

  it("does nothing until the interval passes", async () => {
    const { base, store } = ports();
    store.set(DOTS_REPORT_STATE_KEY, JSON.stringify({ instruction_id: "new", registered_at: NOW - 30 * 60_000 }));
    expect(await createDotsReportDispatch(base).tick()).toEqual({ kind: "skip", reason: "not_due" });
    expect(base.registerOnce).not.toHaveBeenCalled();
    expect(base.closeUnreceived).not.toHaveBeenCalled();
  });

  it("keeps the state and closes nothing when sessions cannot be read", async () => {
    const { base, store } = ports({ sessions: async () => { throw new Error("db busy"); } });
    expect(await createDotsReportDispatch(base).tick()).toEqual({ kind: "skip", reason: "sessions_unavailable" });
    expect(base.closeUnreceived).not.toHaveBeenCalled();
    expect(store.has(DOTS_REPORT_STATE_KEY)).toBe(false);
  });

  it("does not register while disabled", async () => {
    const { base } = ports({ isEnabled: () => false });
    expect(await createDotsReportDispatch(base).tick()).toEqual({ kind: "skip", reason: "disabled" });
    expect(base.registerOnce).not.toHaveBeenCalled();
  });
});
