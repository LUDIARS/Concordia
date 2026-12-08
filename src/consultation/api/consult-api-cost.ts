/**
 * API で動かした相談の 1 ターンを費用台帳 (cost_one_shot_calls) の 1 行にする (純関数)。
 *
 * - トークン数は API の応答の usage をそのまま足す (pause_turn・道具の往復を含む)。
 * - USD は、 Claude は price-table.ts の単価、 OpenAI は env の単価 (consult-api-config.ts) で概算する。
 *   Web 検索の料金も足す (Anthropic は 1,000 回 10 USD。 Web 取得はトークン代だけ)。
 *   単価が無いとき (OpenAI の単価・検索単価が未設定) は 0 にし、 metadata の `priced: false` で「計上できない」と分かるようにする。
 *   計上できないターンがあると、 上限の判定 (consult-api-limits.ts) は次のターンを呼ばない。
 * - 依頼者は ID のハッシュ (`requester`) だけを残す (上限の判定に使う)。 台帳には相談の本文を写さない (prompt は空)。
 * - ts は他の台帳の行と同じくミリ秒。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §8
 */
import { createHash } from "node:crypto";
import type { CostOneShotInput } from "../../db/cost-one-shot-calls-repo.js";
import { ANTHROPIC_WEB_SEARCH_USD_PER_CALL, CACHE_READ_MULTIPLIER, CACHE_WRITE_5M_MULTIPLIER, priceForModel } from "../../cost/price-table.js";
import type { OpenAiConsultPrice } from "./consult-api-config.js";
import type { ConsultTurnOutcome } from "./consult-api-types.js";

/** Anthropic の Web 検索の料金 (単価表 price-table.ts が正本)。 */
export { ANTHROPIC_WEB_SEARCH_USD_PER_CALL };

/** 台帳に残す依頼者の印 (platform:ID の SHA-256 の先頭 32 桁)。 */
export function consultRequesterHash(requesterKey: string): string {
  return createHash("sha256").update(`consult-requester\n${requesterKey}`, "utf8").digest("hex").slice(0, 32);
}

/** 1 ターンの費用 (USD)。 計上できなければ null。 */
export function consultTurnCostUsd(input: {
  vendor: "anthropic" | "openai";
  outcome: ConsultTurnOutcome;
  openAiPrice: OpenAiConsultPrice | null;
}): number | null {
  const { usage, model } = input.outcome;
  if (input.vendor === "anthropic") {
    const price = priceForModel(model);
    if (!price) return null;
    return (usage.inputTokens * price.inputPerMtok
      + usage.cacheReadTokens * price.inputPerMtok * CACHE_READ_MULTIPLIER
      + usage.cacheWriteTokens * price.inputPerMtok * CACHE_WRITE_5M_MULTIPLIER
      + usage.outputTokens * price.outputPerMtok) / 1_000_000
      + usage.webSearchRequests * ANTHROPIC_WEB_SEARCH_USD_PER_CALL;
  }
  const price = input.openAiPrice;
  if (!price) return null;
  if (usage.webSearchRequests > 0 && price.webSearchPer1k === null) return null;
  return (usage.inputTokens * price.inputPerMtok
    + usage.cacheReadTokens * price.cachedInputPerMtok
    + usage.outputTokens * price.outputPerMtok) / 1_000_000
    + usage.webSearchRequests * (price.webSearchPer1k ?? 0) / 1000;
}

export function consultApiCostEntry(input: {
  sessionId: string;
  vendor: "anthropic" | "openai";
  outcome: ConsultTurnOutcome;
  startedAtMs: number;
  durationMs: number;
  cwd: string;
  /** 依頼者の印 (consultRequesterHash)。 分からなければ null。 */
  requester: string | null;
  openAiPrice: OpenAiConsultPrice | null;
}): CostOneShotInput {
  const { usage } = input.outcome;
  const costUsd = consultTurnCostUsd(input);
  const inputTotal = usage.inputTokens + usage.cacheReadTokens + usage.cacheWriteTokens;
  return {
    ts: input.startedAtMs,
    service: "concordia",
    provider: input.vendor === "anthropic" ? "anthropic-api" : "openai-api",
    command: input.vendor === "anthropic" ? "POST /v1/messages" : "POST /v1/responses",
    model: input.outcome.model,
    cwd: input.cwd,
    prompt: "",
    status: input.outcome.kind === "error" ? "error" : "ok",
    exit_code: null,
    duration_ms: input.durationMs,
    input_tokens: inputTotal,
    output_tokens: usage.outputTokens,
    total_tokens: inputTotal + usage.outputTokens,
    cost_usd: costUsd ?? 0,
    metadata_json: JSON.stringify({
      kind: "consult-api",
      session_id: input.sessionId,
      ...(input.requester ? { requester: input.requester } : {}),
      outcome: input.outcome.kind,
      ...(input.outcome.kind === "error" ? { error: input.outcome.detail } : {}),
      requests: usage.requests,
      cache_read_tokens: usage.cacheReadTokens,
      cache_write_tokens: usage.cacheWriteTokens,
      web_search_requests: usage.webSearchRequests,
      web_fetch_requests: usage.webFetchRequests,
      priced: costUsd !== null,
    }),
  };
}
