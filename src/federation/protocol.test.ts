import { describe, expect, it } from "vitest";
import {
  ACTIVITY_DELIVERY_MAX_RESULTS,
  ACTIVITY_REPORT_MAX_DELIVERIES,
  ACTIVITY_REPORT_MAX_RESULTS,
  FEDERATION_PROTOCOL_VERSION,
  parseFederationFrame,
  RETIRED_FRAME_TYPES,
  serializeFederationFrame,
} from "./protocol.js";

describe("federation protocol", () => {
  it("round-trips every frame type", () => {
    const frames = [
      { type: "hello", site_id: "site-a", token: "t", site_version: "1.0.0", platform: "darwin" },
      { type: "welcome", hq_version: "1.0.0", pending_events: 3 },
      { type: "event", seq: 7, payload: { kind: "noop" } },
      { type: "ingress", guild_id: "g1", channel_id: "c1", message_id: "m1", author_id: "u1", author_label: "User", text: "hello", ts: 1 },
      { type: "egress-request", request_id: "r1", guild_id: "g1", channel_id: "c1", text: "hello" },
      { type: "egress-result", request_id: "r1", ok: true },
      { type: "ack", seq: 7 },
      { type: "error", code: "auth_failed", message: "nope" },
    ] as const;
    for (const frame of frames) {
      const parsed = parseFederationFrame(serializeFederationFrame(frame));
      expect(parsed.ok, frame.type).toBe(true);
      if (parsed.ok) expect(parsed.frame.type).toBe(frame.type);
    }
  });

  // 2026-12-06 C2: 旧拠点の usage-report (個人契約のプラン・週間使用率・リセット時刻) は本文を落として受ける。
  it("drops the payload of a retired usage-report from an old site", () => {
    const raw = JSON.stringify({
      v: FEDERATION_PROTOCOL_VERSION, type: "usage-report", generated_at: 3, window_start: 1, window_end: 2,
      providers: [{ provider: "claude-code", plan: "max", weekly_tokens: 10, used_weekly_pct: 42, reset_weekly_at: 9, sampled_at: 3 }],
    });
    const parsed = parseFederationFrame(raw);
    expect(parsed.ok).toBe(true);
    if (!parsed.ok) return;
    expect(parsed.frame).toEqual({ v: FEDERATION_PROTOCOL_VERSION, type: "usage-report" });
    expect(JSON.stringify(parsed.frame)).not.toMatch(/max|used_weekly_pct|reset_weekly_at|providers/);
    expect(RETIRED_FRAME_TYPES).toContain("usage-report");
  });

  it("accepts a delivery report and rejects one over the cap or with fields outside the table (C5)", () => {
    const delivery = { delivery_id: "222222222222222222", status: "ended" as const, started_at: 1, ended_at: 2 };
    const ok = parseFederationFrame(serializeFederationFrame({
      type: "activity-report", date_iso: "2026-10-14", generated_at: 3, delivery_count: 1, deliveries: [delivery],
    }));
    expect(ok.ok).toBe(true);
    const tooMany = parseFederationFrame(JSON.stringify({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 3, delivery_count: 81,
      deliveries: Array.from({ length: ACTIVITY_REPORT_MAX_DELIVERIES + 1 }, () => delivery),
    }));
    expect(tooMany.ok).toBe(false);
    for (const extra of [{ metadata: "{}" }, { title: "題名" }, { repo: "r" }, { branch: "b" }, { provider: "codex" }, { duration_sec: 1 }]) {
      const frame = parseFederationFrame(JSON.stringify({
        v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 3, delivery_count: 1, deliveries: [{ ...delivery, ...extra }],
      }));
      expect(frame.ok, JSON.stringify(extra)).toBe(false);
    }
    // 配送 ID は本社のスレッド ID (snowflake) だけ。 拠点のセッション ID は送れない。
    const sessionId = parseFederationFrame(JSON.stringify({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 3, delivery_count: 1, deliveries: [{ ...delivery, delivery_id: "sess-abc" }],
    }));
    expect(sessionId.ok).toBe(false);
  });

  it("accepts result references (https URL / site artifact id) and enforces the result caps", () => {
    const delivery = { delivery_id: "222222222222222222", status: "ended" as const, started_at: 1, ended_at: 2 };
    const url = { kind: "url", url: "https://github.com/LUDIARS/Concordia/pull/1" };
    const frame = (deliveries: unknown[]) => parseFederationFrame(JSON.stringify({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 3, delivery_count: deliveries.length, deliveries,
    }));
    expect(frame([{ ...delivery, results: [url, { kind: "site-artifact", id: "local-pr:2" }] }]).ok).toBe(true);
    expect(frame([delivery]).ok).toBe(true);
    // 余計な項目 (題名など)・http の URL・PR の形は拒否する。
    expect(frame([{ ...delivery, results: [{ ...url, title: "PR" }] }]).ok).toBe(false);
    expect(frame([{ ...delivery, results: [{ kind: "url", url: "http://example.invalid/x" }] }]).ok).toBe(false);
    expect(frame([{ ...delivery, results: [{ source: "github", repo: "r", number: 1, title: "t", state: "open", url: null }] }]).ok).toBe(false);
    const perDelivery = Array.from({ length: ACTIVITY_DELIVERY_MAX_RESULTS + 1 }, (_, i) => ({ kind: "site-artifact", id: `local-pr:${i}` }));
    expect(frame([{ ...delivery, results: perDelivery }]).ok).toBe(false);
    const full = Array.from({ length: ACTIVITY_DELIVERY_MAX_RESULTS }, (_, i) => ({ kind: "site-artifact", id: `local-pr:${i}` }));
    const atCap = Array.from({ length: ACTIVITY_REPORT_MAX_RESULTS / ACTIVITY_DELIVERY_MAX_RESULTS }, () => ({ ...delivery, results: full }));
    expect(frame(atCap).ok).toBe(true);
    expect(frame([...atCap, { ...delivery, results: [url] }]).ok).toBe(false);
  });

  it("rejects unsupported protocol versions", () => {
    const raw = JSON.stringify({ v: FEDERATION_PROTOCOL_VERSION + 1, type: "ack", seq: 1 });
    const parsed = parseFederationFrame(raw);
    expect(parsed.ok).toBe(false);
    if (!parsed.ok) expect(parsed.reason).toBe("unsupported_version");
  });

  it("rejects non-JSON, unknown types, and schema violations", () => {
    expect(parseFederationFrame("not json").ok).toBe(false);
    const unknown = parseFederationFrame(JSON.stringify({ v: 1, type: "steal-token" }));
    expect(unknown.ok).toBe(false);
    if (!unknown.ok) expect(unknown.reason).toBe("unknown_type");
    const badSite = parseFederationFrame(
      JSON.stringify({ v: 1, type: "hello", site_id: "UPPER CASE", token: "t" }),
    );
    expect(badSite.ok).toBe(false);
  });

  it("rejects Object.prototype keys as frame types without throwing", () => {
    // 素の object literal を type で引くと Object.prototype 由来の値が truthy で
    // 返る。未認証の相手が例外を起こせないよう unknown_type で弾くこと。
    for (const type of ["constructor", "toString", "valueOf", "hasOwnProperty", "__proto__"]) {
      const parsed = parseFederationFrame(JSON.stringify({ v: 1, type }));
      expect(parsed.ok, type).toBe(false);
      if (!parsed.ok) expect(parsed.reason, type).toBe("unknown_type");
    }
  });
});

describe("task assignment frames (SPEC-FED-TASK-ASSIGN)", () => {
  const assignment = {
    assignment_id: "as-1", task_id: "t1", lease_expires_at: 10, contract: "org-key", stage: "review",
    project: "concordia", provider: "claude", data_class: "internal", untrusted_input: false, brief: "依頼の写し",
  } as const;

  it("round-trips every task frame", () => {
    const frames = [
      {
        type: "task-claim", request_id: "q1", capacity: 2,
        capabilities: { runner_kind: "personal", providers: ["claude"], projects: ["concordia"], contracts: ["org-key"], data_class_max: "internal" },
      },
      { type: "task-assign", request_id: "q1", assignments: [assignment] },
      { type: "task-heartbeat", assignment_ids: ["as-1"] },
      { type: "task-lease", leases: [{ assignment_id: "as-1", lease_expires_at: 20 }, { assignment_id: "as-2", lease_expires_at: null }] },
      { type: "task-verdict", assignment_id: "as-1", verdict: "proceed", reason: "未着手" },
      { type: "task-result", assignment_id: "as-1", outcome: "done", summary: "済", result_url: "https://example.com/pr/1", usage: { input_tokens: 1, output_tokens: 2 } },
      { type: "task-result-ack", assignment_id: "as-1", accepted: true, reason: "duplicate" },
    ] as const;
    for (const frame of frames) {
      const parsed = parseFederationFrame(serializeFederationFrame(frame));
      expect(parsed.ok, frame.type).toBe(true);
      if (parsed.ok) expect(parsed.frame.type).toBe(frame.type);
    }
  });

  // CC-TASK-INV-02: 配るタスクは組織キーだけ。 個人契約の値はフレームの段階で弾く。
  it("rejects an assignment or claim that names a contract other than org-key", () => {
    for (const contract of ["personal", "subscription", ""]) {
      const assign = parseFederationFrame(JSON.stringify({ v: 1, type: "task-assign", request_id: "q1", assignments: [{ ...assignment, contract }] }));
      expect(assign.ok, contract).toBe(false);
      const claim = parseFederationFrame(JSON.stringify({
        v: 1, type: "task-claim", request_id: "q1", capacity: 1,
        capabilities: { runner_kind: "personal", providers: [], projects: [], contracts: [contract], data_class_max: "public" },
      }));
      expect(claim.ok, contract).toBe(false);
    }
  });

  it("rejects fields outside the assignment table and an oversized brief", () => {
    for (const extra of [{ api_key: "sk-x" }, { token: "t" }, { cwd: "/tmp" }]) {
      const frame = parseFederationFrame(JSON.stringify({ v: 1, type: "task-assign", request_id: "q1", assignments: [{ ...assignment, ...extra }] }));
      expect(frame.ok, JSON.stringify(extra)).toBe(false);
    }
    const big = parseFederationFrame(JSON.stringify({ v: 1, type: "task-assign", request_id: "q1", assignments: [{ ...assignment, brief: "x".repeat(8_001) }] }));
    expect(big.ok).toBe(false);
  });

  it("rejects a claim capability block with extra fields (the key itself is never sent)", () => {
    const frame = parseFederationFrame(JSON.stringify({
      v: 1, type: "task-claim", request_id: "q1", capacity: 1,
      capabilities: { runner_kind: "personal", providers: [], projects: [], contracts: ["org-key"], data_class_max: "public", org_key: "sk-x" },
    }));
    expect(frame.ok).toBe(false);
  });
});
