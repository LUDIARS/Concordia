/**
 * API で動かす相談の、 vendor に依らない会話・道具・結果の形。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION)
 */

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
  | { kind: "error"; detail: string; usage: ConsultUsage; model: string };

/** サーバー側の道具の設定 (vendor の API が実行する道具)。 */
export interface ConsultServerTools {
  /** Web 取得 (Anthropic の web_fetch) を渡すか。 子会社・組織外の相談では渡さない。 */
  webFetch: boolean;
  /** Web 取得を許すドメイン (null なら Console の Capabilities の設定と API の既定に従う)。 */
  webFetchAllowedDomains: readonly string[] | null;
}

export interface ConsultModelRequest {
  system: string;
  turns: readonly ConsultTurn[];
  tools: readonly ConsultCcTool[];
  serverTools: ConsultServerTools;
  signal: AbortSignal;
}

export interface ConsultModelClient {
  readonly vendor: "anthropic" | "openai";
  readonly model: string;
  runTurn(request: ConsultModelRequest): Promise<ConsultTurnOutcome>;
}

export function emptyUsage(): ConsultUsage {
  return { inputTokens: 0, outputTokens: 0, cacheReadTokens: 0, cacheWriteTokens: 0, webSearchRequests: 0, webFetchRequests: 0, requests: 0 };
}
