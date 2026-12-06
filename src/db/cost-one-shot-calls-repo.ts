import type Database from "better-sqlite3";

export type CostOneShotStatus = "ok" | "error" | "timeout" | "unknown";

export interface CostOneShotInput {
  ts?: number;
  service: string;
  provider: string;
  command?: string;
  model?: string | null;
  cwd?: string | null;
  prompt: string;
  status?: CostOneShotStatus;
  exit_code?: number | null;
  duration_ms?: number | null;
  input_tokens?: number;
  output_tokens?: number;
  total_tokens?: number;
  cost_usd?: number;
  metadata_json?: string;
}

export interface CostOneShotRow extends Required<Omit<CostOneShotInput, "ts" | "model" | "cwd" | "exit_code" | "duration_ms">> {
  id: number;
  ts: number;
  model: string | null;
  cwd: string | null;
  exit_code: number | null;
  duration_ms: number | null;
}

/**
 * 一覧で返す 1 行。 `prompt` 本文は含めず、 長さだけを返す。
 *
 * prompt は大きくなり得て、 limit は 500 まで許すので、 本文を載せると応答が
 * 容易に数百 MB になる。 一覧の用途は
 * 「いつ・どのサービスが・いくら使ったか」 の把握なので、 本文は要らない。 一方で
 * 「その呼び出しの prompt がどれだけ大きかったか」 はコストの読み解きに効くため、
 * 文字数だけ残す。
 */
export interface CostOneShotListRow extends Omit<CostOneShotRow, "prompt"> {
  /**
   * prompt 本文の文字数。 本文そのものは返さない。 保存期間で本文を消した行は、 消す前に
   * metadata_json へ残した `prompt_chars` を返す (spec/data/log-retention.md §2)。
   */
  prompt_chars: number;
}

export interface CostOneShotSummaryRow {
  service: string;
  provider: string;
  calls: number;
  ok_calls: number;
  error_calls: number;
  input_tokens: number;
  output_tokens: number;
  total_tokens: number;
  cost_usd: number;
  last_ts: number;
}

function clampInt(v: unknown, fallback = 0): number {
  return typeof v === "number" && Number.isFinite(v) ? Math.max(0, Math.floor(v)) : fallback;
}

function optionalInt(v: unknown): number | null {
  return typeof v === "number" && Number.isFinite(v) ? Math.floor(v) : null;
}

function statusOf(v: unknown): CostOneShotStatus {
  return v === "ok" || v === "error" || v === "timeout" ? v : "unknown";
}

export class CostOneShotCallsRepo {
  constructor(private readonly db: Database.Database) {}

  insert(input: CostOneShotInput): number {
    const service = input.service.trim();
    const provider = input.provider.trim();
    if (!service) throw new Error("service required");
    if (!provider) throw new Error("provider required");

    const total = input.total_tokens ?? ((input.input_tokens ?? 0) + (input.output_tokens ?? 0));
    const r = this.db
      .prepare(
        `INSERT INTO cost_one_shot_calls
          (ts, service, provider, command, model, cwd, prompt, status, exit_code, duration_ms,
           input_tokens, output_tokens, total_tokens, cost_usd, metadata_json)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
      )
      .run(
        clampInt(input.ts, Date.now()),
        service,
        provider,
        input.command?.trim() ?? "",
        input.model ?? null,
        input.cwd ?? null,
        input.prompt,
        statusOf(input.status),
        optionalInt(input.exit_code),
        optionalInt(input.duration_ms),
        clampInt(input.input_tokens),
        clampInt(input.output_tokens),
        clampInt(total),
        typeof input.cost_usd === "number" && Number.isFinite(input.cost_usd) ? input.cost_usd : 0,
        input.metadata_json ?? "{}",
      );
    return Number(r.lastInsertRowid);
  }

  /**
   * 直近の呼び出し一覧。 `prompt` 本文は返さない ({@link CostOneShotListRow})。
   * 本文が要る用途が出てきたら、 1 件取得の口を別に足すこと。 一覧に本文を戻さない。
   */
  listRecent(limit = 100): CostOneShotListRow[] {
    const n = Math.max(1, Math.min(500, Math.floor(limit)));
    return this.db
      .prepare(
        `SELECT id, ts, service, provider, command, model, cwd,
                CASE WHEN prompt <> '' THEN LENGTH(prompt)
                     WHEN json_valid(metadata_json) THEN COALESCE(json_extract(metadata_json, '$.prompt_chars'), 0)
                     ELSE 0 END AS prompt_chars,
                status, exit_code, duration_ms,
                input_tokens, output_tokens, total_tokens, cost_usd, metadata_json
           FROM cost_one_shot_calls
          ORDER BY ts DESC, id DESC
          LIMIT ?`,
      )
      .all(n) as CostOneShotListRow[];
  }

  /**
   * `ts < cutoffMs` の行の prompt 本文を最大 `limit` 件消す。 行 (費用・状態などのメタデータ) は残し、
   * 文字数と消した時刻を metadata_json に移す。 消した件数を返す (0 なら対象が尽きた)。
   * 本文を持つのは Corporate の監査に要る期間だけにする (spec/data/log-retention.md §2)。
   */
  clearPromptsOlderThan(cutoffMs: number, limit: number, nowMs: number = Date.now()): number {
    const r = this.db
      .prepare(
        `UPDATE cost_one_shot_calls
            SET metadata_json = json_set(
                  CASE WHEN json_valid(metadata_json) THEN metadata_json ELSE '{}' END,
                  '$.prompt_chars', LENGTH(prompt),
                  '$.prompt_cleared_at', ?),
                prompt = ''
          WHERE id IN (
            SELECT id FROM cost_one_shot_calls
             WHERE ts < ? AND prompt <> ''
             ORDER BY id LIMIT ?)`,
      )
      .run(Math.floor(nowMs), Math.floor(cutoffMs), Math.max(1, Math.floor(limit)));
    return Number(r.changes ?? 0);
  }

  /** `ts < cutoffMs` の行を最大 `limit` 件消す。 消した件数を返す。 監査の保存期間を過ぎた記録に使う。 */
  purgeOlderThan(cutoffMs: number, limit: number): number {
    const r = this.db
      .prepare(
        `DELETE FROM cost_one_shot_calls
          WHERE id IN (SELECT id FROM cost_one_shot_calls WHERE ts < ? ORDER BY id LIMIT ?)`,
      )
      .run(Math.floor(cutoffMs), Math.max(1, Math.floor(limit)));
    return Number(r.changes ?? 0);
  }

  summarySince(sinceMs: number): CostOneShotSummaryRow[] {
    return this.db
      .prepare(
        `SELECT service, provider,
                COUNT(*) AS calls,
                SUM(CASE WHEN status = 'ok' THEN 1 ELSE 0 END) AS ok_calls,
                SUM(CASE WHEN status IN ('error', 'timeout') THEN 1 ELSE 0 END) AS error_calls,
                SUM(input_tokens) AS input_tokens,
                SUM(output_tokens) AS output_tokens,
                SUM(total_tokens) AS total_tokens,
                SUM(cost_usd) AS cost_usd,
                MAX(ts) AS last_ts
           FROM cost_one_shot_calls
          WHERE ts >= ?
          GROUP BY service, provider
          ORDER BY cost_usd DESC, total_tokens DESC, calls DESC`,
      )
      .all(Math.floor(sinceMs)) as CostOneShotSummaryRow[];
  }
  /**
   * API で動かした相談 (metadata の kind = consult-api) の、 指定時刻以降の回数・費用 (相談 API の上限の判定に使う)。
   * 依頼者は metadata の requester (依頼者 ID のハッシュ)、 セッションは session_id で絞る。
   */
  consultApiUsageSince(input: { sinceMs: number; requester?: string; sessionId?: string }): { turns: number; usd: number; unpriced: number } {
    const row = this.db
      .prepare(
        `SELECT COUNT(*) AS turns,
                COALESCE(SUM(cost_usd), 0) AS usd,
                COALESCE(SUM(CASE WHEN json_extract(metadata_json, '$.priced') = 0 THEN 1 ELSE 0 END), 0) AS unpriced
           FROM cost_one_shot_calls
          WHERE ts >= ? AND service = 'concordia' AND json_valid(metadata_json)
            AND json_extract(metadata_json, '$.kind') = 'consult-api'
            AND (? IS NULL OR json_extract(metadata_json, '$.requester') = ?)
            AND (? IS NULL OR json_extract(metadata_json, '$.session_id') = ?)`,
      )
      .get(Math.floor(input.sinceMs), input.requester ?? null, input.requester ?? null, input.sessionId ?? null, input.sessionId ?? null) as
        { turns: number; usd: number; unpriced: number };
    return { turns: Number(row.turns), usd: Number(row.usd), unpriced: Number(row.unpriced) };
  }
}
