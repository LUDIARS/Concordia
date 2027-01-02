import { describe, expect, it } from "vitest";
import type { DelegationRunRow } from "../../db/delegation-repo.js";
import { summarizeSidecarObservation } from "./observation.js";
import type { SidecarInvokeEventRow, SidecarRouteDecisionRow } from "./records-repo.js";

function event(id: number, outcome: SidecarInvokeEventRow["outcome"], runId: string | null, requestKey: string | null, code: string | null = null): SidecarInvokeEventRow {
  return { id, parent_session_id: "p", request_key: requestKey, run_id: runId, outcome, code, detail: null, created_at: id };
}

describe("summarizeSidecarObservation", () => {
  it("counts sidecar children, attempts, rejections and routes without inventing a cost", () => {
    const runs = [
      { id: "r1", status: "completed", created_at: 1_000, finished_at: 4_000 },
      { id: "r2", status: "failed", created_at: 2_000, finished_at: 3_000 },
      { id: "r3", status: "running", created_at: 5_000, finished_at: null },
      { id: "other", status: "completed", created_at: 1, finished_at: 2 },
    ] as DelegationRunRow[];
    const events = [
      event(1, "allowed", "r1", "k#v1"),
      event(2, "allowed", "r2", "k#v1"),
      event(3, "launch_failed", null, "k#v1"),
      event(4, "allowed", "r3", "j#v1"),
      event(5, "rejected", null, null, "sidecar_concurrency_limit"),
    ];
    const routes = [
      { route: "sidecar", reason: "bounded_work", uncertainty: "low" },
      { route: "parent", reason: "classifier_unavailable", uncertainty: "high" },
    ] as SidecarRouteDecisionRow[];
    const summary = summarizeSidecarObservation({ parentSessionId: "p", runs, invokeEvents: events, routeDecisions: routes });
    expect(summary.children).toEqual({
      total: 3,
      by_status: { completed: 1, failed: 1, running: 1 },
      finished: 2,
      median_duration_ms: 2_000,
    });
    expect(summary.requests).toEqual([
      { request_key: "j#v1", attempts: 1, launch_failures: 0 },
      { request_key: "k#v1", attempts: 3, launch_failures: 1 },
    ]);
    expect(summary.rejections).toEqual({ sidecar_concurrency_limit: 1 });
    expect(summary.routes).toEqual({
      total: 2,
      by_route: { sidecar: 1, parent: 1 },
      by_reason: { bounded_work: 1, classifier_unavailable: 1 },
      high_uncertainty: 1,
    });
    expect(summary.cost.status).toBe("not_measured");
  });
});

describe("summarizeSidecarObservation cost (CC-ASTRA-COST-01)", () => {
  it("separates cached / uncached / compact and never prices an unpriced model as zero", () => {
    const usage = [
      { provider: "anthropic", response_id: "r1", parent_session_id: "p", run_id: null, kind: "parent",
        model: "claude-sonnet-5", uncached_input_tokens: 1_000_000, cached_input_tokens: 1_000_000,
        output_tokens: 100_000, created_at: 1 },
      { provider: "openai", response_id: "r2", parent_session_id: "p", run_id: "run1", kind: "compact",
        model: "gpt-unknown", uncached_input_tokens: 10, cached_input_tokens: 0, output_tokens: 5, created_at: 2 },
    ] as const;
    const summary = summarizeSidecarObservation({
      parentSessionId: "p", runs: [], invokeEvents: [], routeDecisions: [], usage: [...usage],
    });
    expect(summary.cost).toMatchObject({
      status: "measured",
      records: 2,
      by_kind: {
        parent: { uncached_input_tokens: 1_000_000, cached_input_tokens: 1_000_000, output_tokens: 100_000 },
        compact: { uncached_input_tokens: 10, cached_input_tokens: 0, output_tokens: 5 },
      },
      // sonnet-5: 入力 $3/Mtok、cached は 0.1 倍、出力 $15/Mtok → 3 + 0.3 + 1.5
      priced_usd: 4.8,
      unpriced_tokens: 15,
      unpriced_models: ["gpt-unknown"],
    });
  });
});
