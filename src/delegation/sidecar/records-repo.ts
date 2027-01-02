/**
 * Sidecar の振り分け判定と起動可否の記録 (adapter)。
 *
 * 分類器の誤判定・拒否・再試行を後から数えるための台帳で、判断そのものは持たない
 * (判断は route-policy.ts / gate.ts の純関数)。 秘密や依頼本文は保存しない —
 * input_json は判定入力の構造化値だけ。
 *
 * @implements spec/feature/astra-with-sidecar.md §費用の根拠と評価
 */

import type { DbQueryable } from "../../db/port/types.js";
import { queryOne } from "../../db/port/db-port.js";
import type { SidecarRouteDecision, SidecarRouteInput } from "./route-policy.js";

export type SidecarInvokeOutcome = "allowed" | "rejected" | "launch_failed";

export interface SidecarRouteDecisionRow {
  id: number;
  parent_session_id: string;
  task_reference: string | null;
  request_version: number | null;
  route: SidecarRouteDecision["route"];
  reason: string;
  uncertainty: SidecarRouteDecision["uncertainty"];
  source: SidecarRouteDecision["source"];
  classifier_model: string | null;
  budget_minutes: number | null;
  input_json: string;
  created_at: number;
}

export interface SidecarInvokeEventRow {
  id: number;
  parent_session_id: string;
  request_key: string | null;
  run_id: string | null;
  outcome: SidecarInvokeOutcome;
  code: string | null;
  detail: string | null;
  created_at: number;
}

export class SidecarRecordsRepo {
  constructor(private readonly db: DbQueryable) {}

  async recordRouteDecision(input: {
    parentSessionId: string;
    taskReference: string | null;
    requestVersion: number | null;
    decision: SidecarRouteDecision & { classifierModel: string | null };
    routeInput: SidecarRouteInput;
    now: number;
  }): Promise<SidecarRouteDecisionRow> {
    return (await queryOne<SidecarRouteDecisionRow>(this.db, `INSERT INTO sidecar_route_decisions
        (parent_session_id, task_reference, request_version, route, reason, uncertainty, source,
         classifier_model, budget_minutes, input_json, created_at)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING *`, [input.parentSessionId,
      input.taskReference,
      input.requestVersion,
      input.decision.route,
      input.decision.reason,
      input.decision.uncertainty,
      input.decision.source,
      input.decision.classifierModel,
      input.decision.budgetMinutes,
      JSON.stringify(input.routeInput),
      input.now]))!;
  }

  async recordInvokeEvent(input: {
    parentSessionId: string;
    requestKey: string | null;
    runId: string | null;
    outcome: SidecarInvokeOutcome;
    code: string | null;
    detail: string | null;
    now: number;
  }): Promise<void> {
    await this.db.exec(`INSERT INTO sidecar_invoke_events (parent_session_id, request_key, run_id, outcome, code, detail, created_at)
       VALUES (?, ?, ?, ?, ?, ?, ?)`, [input.parentSessionId,
      input.requestKey,
      input.runId,
      input.outcome,
      input.code,
      input.detail?.slice(0, 2000) ?? null,
      input.now]);
  }

  async listRouteDecisions(parentSessionId: string, limit = 100): Promise<SidecarRouteDecisionRow[]> {
    return await this.db.query<SidecarRouteDecisionRow>(`SELECT * FROM sidecar_route_decisions WHERE parent_session_id = ?
       ORDER BY created_at DESC, id DESC LIMIT ?`, [parentSessionId, limit]);
  }

  async listInvokeEvents(parentSessionId: string, limit = 100): Promise<SidecarInvokeEventRow[]> {
    return await this.db.query<SidecarInvokeEventRow>(`SELECT * FROM sidecar_invoke_events WHERE parent_session_id = ?
       ORDER BY created_at DESC, id DESC LIMIT ?`, [parentSessionId, limit]);
  }

  /**
   * provider の消費を response ID 単位で記録する (CC-ASTRA-COST-01)。
   * 同じ (provider, response_id) の再送は二重に数えず duplicate を返し、
   * 内容が食い違う再送は mismatch として知らせる (黙って上書き・合算しない)。
   */
  async recordUsage(input: SidecarUsageInput): Promise<{ kind: "recorded" | "duplicate" | "mismatch"; row: SidecarUsageRow }> {
    const inserted = await queryOne<SidecarUsageRow>(this.db, `INSERT INTO sidecar_usage_records
        (provider, response_id, parent_session_id, run_id, kind, model,
         uncached_input_tokens, cached_input_tokens, output_tokens, created_at)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
       ON CONFLICT(provider, response_id) DO NOTHING RETURNING *`, [
      input.provider, input.responseId, input.parentSessionId, input.runId, input.kind, input.model,
      input.uncachedInputTokens, input.cachedInputTokens, input.outputTokens, input.now,
    ]);
    if (inserted) return { kind: "recorded", row: inserted };
    const existing = (await queryOne<SidecarUsageRow>(this.db,
      `SELECT * FROM sidecar_usage_records WHERE provider = ? AND response_id = ?`,
      [input.provider, input.responseId]))!;
    const same = existing.parent_session_id === input.parentSessionId
      && existing.run_id === input.runId
      && existing.kind === input.kind
      && existing.model === input.model
      && existing.uncached_input_tokens === input.uncachedInputTokens
      && existing.cached_input_tokens === input.cachedInputTokens
      && existing.output_tokens === input.outputTokens;
    return { kind: same ? "duplicate" : "mismatch", row: existing };
  }

  async listUsage(parentSessionId: string, limit = 5000): Promise<SidecarUsageRow[]> {
    return await this.db.query<SidecarUsageRow>(`SELECT * FROM sidecar_usage_records WHERE parent_session_id = ?
       ORDER BY created_at ASC, provider ASC, response_id ASC LIMIT ?`, [parentSessionId, limit]);
  }
}

export type SidecarUsageKind = "parent" | "sidecar" | "classifier" | "compact";

export interface SidecarUsageRow {
  provider: string;
  response_id: string;
  parent_session_id: string;
  run_id: string | null;
  kind: SidecarUsageKind;
  model: string;
  uncached_input_tokens: number;
  cached_input_tokens: number;
  output_tokens: number;
  created_at: number;
}

export interface SidecarUsageInput {
  provider: string;
  responseId: string;
  parentSessionId: string;
  runId: string | null;
  kind: SidecarUsageKind;
  model: string;
  uncachedInputTokens: number;
  cachedInputTokens: number;
  outputTokens: number;
  now: number;
}
