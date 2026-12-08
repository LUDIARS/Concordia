/**
 * API で動かす相談の、 vendor に依らない会話・道具・結果の形。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION)
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2・§6.5
 */
import type { EstimateInputPart } from "../../org-budget/budget-estimate.js";
import type { OrgBudgetRefusalReason } from "../../org-budget/budget-refusal.js";

/** Cc が読み込んで発言に添える添付の中身 (相談部屋の添付の置き場所の中のファイルだけ)。 */
export type ConsultAttachmentPart =
  | { kind: "image"; name: string; mediaType: "image/png" | "image/jpeg" | "image/gif" | "image/webp"; base64: string }
  | { kind: "pdf"; name: string; base64: string }
  | { kind: "text"; name: string; text: string; truncated: boolean }
  /** 読めなかった・上限を超えた添付。 モデルにはその旨だけを伝える。 */
  | { kind: "missing"; name: string; reason: string };

export interface ConsultTurn {
  role: "user" | "assistant";
  text: string;
  attachments: readonly ConsultAttachmentPart[];
}

/** Cc 側で実装する道具 (ローカルのファイル・シェルには触れない)。 */
export interface ConsultCcTool {
  name: string;
  description: string;
  /** JSON Schema (additionalProperties: false・required を持つ)。 */
  inputSchema: Record<string, unknown>;
  run(input: unknown, signal: AbortSignal): Promise<{ text: string; isError: boolean }>;
}

export interface ConsultUsage {
  inputTokens: number;
  outputTokens: number;
  cacheReadTokens: number;
  cacheWriteTokens: number;
  /** cacheWriteTokens のうち 1 時間のキャッシュ書き込み (分からなければ 0 = 5 分として数える)。 */
  cacheWrite1hTokens: number;
  webSearchRequests: number;
  webFetchRequests: number;
  /** API 呼び出しの回数 (pause_turn・道具の往復を含む)。 */
  requests: number;
}

export type ConsultTurnOutcome =
  | { kind: "answer"; text: string; usage: ConsultUsage; model: string }
  /** モデルが安全上の理由で断った (stop_reason refusal 等)。 */
  | { kind: "refusal"; usage: ConsultUsage; model: string }
  /** 呼び出しの失敗。 detail はキーを含めない識別子だけ。 */
  | { kind: "error"; detail: string; usage: ConsultUsage; model: string }
  /** 組織キー予算の予約が通らず、 そこでターンを止めた (spec org-key-budget §6.2)。 */
  | { kind: "budget"; reason: OrgBudgetRefusalReason; usage: ConsultUsage; model: string };

/** サーバー側の道具の設定 (vendor の API が実行する道具)。 */
export interface ConsultServerTools {
  /** Web 取得 (Anthropic の web_fetch) を渡すか。 子会社・組織外の相談では渡さない。 */
  webFetch: boolean;
  /** Web 取得を許すドメイン (null なら Console の Capabilities の設定と API の既定に従う)。 */
  webFetchAllowedDomains: readonly string[] | null;
}

/** 1 回の呼び出しの見積もりに使う中身 (client が要求本文から作る)。 */
export interface ConsultCallPlan {
  parts: EstimateInputPart[];
  maxOutputTokens: number;
  /** Web 検索の `max_uses` (使わなければ 0)。 */
  webSearchUses: number;
  /** Web 取得の `max_uses` と `max_content_tokens` (使わなければ null)。 */
  webFetch: { uses: number; maxContentTokens: number } | null;
  /** 道具の回数に上限が無いなど、 最大の費用を決められない (予約は通らない)。 */
  unbounded?: boolean;
  /** 予算が足りないとき、 道具の回数を減らした形で予約してよいか (ターンの最初の呼び出しだけ)。 */
  reducible: boolean;
}

export type ConsultCallReservation =
  | { ok: true; ticket: string; webSearchUses: number; webFetchUses: number }
  | { ok: false; reason: OrgBudgetRefusalReason };

/** 組織キー予算の口 (1 ターン分)。 API を呼ぶたびに予約し、 応答のあとで精算する。 */
export interface ConsultCallMeter {
  reserve(plan: ConsultCallPlan): Promise<ConsultCallReservation>;
  /** 応答の usage (この 1 回の呼び出しの分) で精算する。 usage が得られなければ null (見積もり額で estimated)。 */
  settle(ticket: string, result: { usage: ConsultUsage | null; model: string }): Promise<void>;
}

export interface ConsultModelRequest {
  system: string;
  turns: readonly ConsultTurn[];
  tools: readonly ConsultCcTool[];
  serverTools: ConsultServerTools;
  signal: AbortSignal;
  /** 組織キー予算の口。 無ければ呼ばない (client は予約なしでは API を呼ばない)。 */
  meter: ConsultCallMeter;
  /** 事業者へ送る依頼者の仮名の ID (Anthropic の metadata.user_id・OpenAI の safety_identifier)。 */
  endUserId: string | null;
}

export interface ConsultModelClient {
  readonly vendor: "anthropic" | "openai";
  readonly model: string;
  runTurn(request: ConsultModelRequest): Promise<ConsultTurnOutcome>;
}

export function emptyUsage(): ConsultUsage {
  return { inputTokens: 0, outputTokens: 0, cacheReadTokens: 0, cacheWriteTokens: 0, cacheWrite1hTokens: 0, webSearchRequests: 0, webFetchRequests: 0, requests: 0 };
}

/** usage を足す (total を書き換える)。 */
export function addConsultUsage(total: ConsultUsage, part: ConsultUsage): void {
  total.inputTokens += part.inputTokens;
  total.outputTokens += part.outputTokens;
  total.cacheReadTokens += part.cacheReadTokens;
  total.cacheWriteTokens += part.cacheWriteTokens;
  total.cacheWrite1hTokens += part.cacheWrite1hTokens;
  total.webSearchRequests += part.webSearchRequests;
  total.webFetchRequests += part.webFetchRequests;
  total.requests += part.requests;
}
