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
} from "./dots-session-report.js";
import { createDotsReportDispatch, type DotsReportDispatchPorts } from "./dots-session-report-dispatch.js";
import type { SessionWithProgress } from "./session-progress-view.js";

// 2027-01-15T03:12:30Z = 2027-01-15 12:12:30 JST
const NOW = Date.UTC(2027, 0, 15, 3, 12, 30);

function row(id: string, patch: Partial<SessionWithProgress> = {}): SessionWithProgress {
  return {
    session_id: id, project: "Cc", branch: "feat/x", followup_state: null, fingerprint: null, unchanged_count: 0,
    current_task: "設計書を直す\n詳細は省略", side_summary: "会話の要約は報告に入れない", side_reported_at: null,
    last_activity_at: Math.floor(NOW / 1000) - 600, last_skip_reason: null, updated_at: NOW,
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

describe("報告の中身 (CC-CTL-INV-11)", () => {
  it("carries only allow-listed fields, attention first", () => {
    const params = buildDotsReportParams({
      rows: [row("w"), row("h", { status: "human_wait" }), row("s", { status: "stalled", last_activity_at: Math.floor(NOW / 1000) - 7200 })],
      nowMs: NOW, intervalMinutes: 60, dedupeKey: "control-report:k",
    });
    expect(params.sessions.map((s) => s.session_id)).toEqual(["s", "h", "w"]);
    expect(params.counts).toEqual({ stalled: 1, human_wait: 1, working: 1 });
    expect(params.dedupe_key).toBe("control-report:k");
    expect(params.sessions[0]).toMatchObject({
      status_label: "停止", idle_minutes: 120, current_task: "設計書を直す", current_step: "直す",
      steps_completed: 1, steps_total: 3, followup_rate: 40, work_phase: "実装", tasks: [{ reference: "actio:abc", status: "doing" }],
    });
    const text = JSON.stringify(params);
    expect(text).not.toContain("会話の要約");
    expect(text).not.toContain("discord.com");
  });

  it("drops sessions from the end to fit the byte limit and counts them", () => {
    const rows = Array.from({ length: 80 }, (_, i) => row(`s${i}`, { current_task: "長い作業名".repeat(40) }));
    const params = buildDotsReportParams({ rows, nowMs: NOW, intervalMinutes: 60, dedupeKey: "control-report:k" });
    expect(Buffer.byteLength(JSON.stringify(params), "utf8")).toBeLessThanOrEqual(DOTS_REPORT_PARAMS_MAX_BYTES);
    expect(params.total).toBe(80);
    expect(params.truncated).toBe(80 - params.sessions.length);
    expect(params.truncated).toBeGreaterThan(0);
  });

  it("marks unreadable task links and unclassified sessions", () => {
    const params = buildDotsReportParams({
      rows: [row("u", { status: null, progress: { steps_completed: 0, steps_total: 0, followup_rate: null, tasks: { state: "unavailable" } } })],
      nowMs: NOW, intervalMinutes: 60, dedupeKey: "control-report:k",
    });
    expect(params.sessions[0]).toMatchObject({ status_label: "未分類", tasks: "unavailable" });
    expect(params.counts).toEqual({ unclassified: 1 });
  });

  it("titles a report with the count needing attention", () => {
    expect(renderDotsReportTitle({ total: 3, counts: { stalled: 1, human_wait: 1, working: 1 } })).toBe("動いているセッションの定期報告 (3 件、手当てが要る 2 件)");
    expect(renderDotsReportTitle({ total: 0, counts: {} })).toBe("動いているセッションの定期報告 (0 件)");
  });
});

function ports(patch: Partial<DotsReportDispatchPorts> = {}) {
  const store = new Map<string, string>();
  const base: DotsReportDispatchPorts = {
    isEnabled: () => true,
    intervalMinutes: () => 60,
    sessions: async () => [row("a")],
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
