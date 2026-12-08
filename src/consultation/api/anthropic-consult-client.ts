/**
 * 相談を Anthropic Messages API (`POST /v1/messages`) で 1 ターン動かす (adapter)。
 *
 * - 認証は組織名義のキー (`CONCORDIA_ANTHROPIC_API_KEY`) だけ。 呼び出し側がキーを渡す。 キーが無ければ作らない。
 * - モデルは claude-api スキルで確かめた `claude-opus-5-5`。 thinking は adaptive、 effort は medium を明示する
 *   (Opus 5.5 は thinking を止められず、 effort の既定も medium)。 前のターンの thinking は持ち越さない (履歴は文字だけ)。
 * - 道具: サーバー側の Web 検索 `web_search_20260318` と Web 取得 `web_fetch_20260318`、 Cc 側の道具 (fetch_link)。
 *   ローカルのファイル・シェルの道具は渡さない。
 *   - どちらも `allowed_callers: ["direct"]` (モデルが直接呼ぶだけ。 code execution 経由の動的フィルタを使わない = ZDR の対象)。
 *   - Web 取得は `url_sources.client_tool_results: none` (Cc 側の道具の結果に出た URL は取得させない。 相談者の発言と
 *     検索結果の URL だけ)。 許すドメインは env で指定できる。 子会社・組織外の相談では Web 取得を渡さない。
 * - `pause_turn` は応答をそのまま assistant として足して送り直す (追加の発言は足さない)。
 *   Cc 側の道具の呼び出し (`tool_use`) は実行して tool_result を 1 つの発言で返す。
 * - 安全上の拒否 (`refusal`) に備え、 サーバー側の切り替え (`fallbacks: "default"`、 beta `server-side-fallback-2026-07-01`) を付ける。
 *   切り替えの後に応答を送り直すときは、 公式の手順どおり最後の `fallback` ブロックより前の thinking / redacted_thinking /
 *   tool_use と、 対になっていない server_tool_use を落とす (echoableAssistantBlocks)。
 * - 回答は最後の呼び出しの文だけを使う (道具の前置きの文は回答に入れない)。 応答は stream しない (max_tokens 16,000)。
 * - プロンプトキャッシュは最上位の `cache_control` (自動、 5 分) を使う。 1 時間のキャッシュは使わない。
 * - 組織キー予算 (spec org-key-budget §6.2): 呼び出しのたびに、 要求本文から最大の費用を見積もって予約し (meter.reserve)、
 *   応答の usage (その 1 回の分) で精算する (meter.settle)。 予約が通らなければ、 そこでターンを止める (kind budget)。
 *   応答が得られなかった呼び出しは usage 無しで精算する (見積もり額のまま estimated)。
 *   道具の回数 (`max_uses`) はターンの最初の予約で決め、 同じターンの中では変えない (道具の定義を途中で変えない)。
 *   予算が足りなければ、 最初の予約だけ道具の回数を減らした形で取る。
 * - Web 取得に `max_content_tokens` を付けて、 取得した本文の上限を決める (見積もりに使う)。
 * - 依頼者の仮名の ID を `metadata.user_id` に送る (spec org-key-budget §6.5)。
 * SDK (`@anthropic-ai/sdk`) を足すと共有の node_modules を変えるため、 このリポジトリの既存の呼び出し
 * (cloud-work/claude-adapter.ts) と同じく fetch で呼ぶ。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §5
 */
import { consultAttachmentText } from "./consult-api-attachment-text.js";
import { consultHttpErrorDetail, postConsultJson, type ConsultFetch } from "./consult-api-http.js";
import { requestEstimateParts } from "./consult-api-estimate.js";
import {
  addConsultUsage,
  emptyUsage,
  type ConsultCcTool,
  type ConsultModelClient,
  type ConsultModelRequest,
  type ConsultServerTools,
  type ConsultTurn,
  type ConsultTurnOutcome,
  type ConsultUsage,
} from "./consult-api-types.js";

export const ANTHROPIC_MESSAGES_URL = "https://api.anthropic.com/v1/messages";
export const ANTHROPIC_VERSION = "2023-06-01";
export const ANTHROPIC_FALLBACK_BETA = "server-side-fallback-2026-07-01";
/** 1 ターンの API 呼び出しの上限 (pause_turn の再開・Cc 側の道具の往復を含む)。 */
export const ANTHROPIC_MAX_REQUESTS_PER_TURN = 8;
/** `max_tokens` (見積もりでは全部使ったとして数える)。 */
export const ANTHROPIC_MAX_TOKENS = 16_000;
/** Web 検索・Web 取得の 1 回の呼び出しの `max_uses`。 */
export const ANTHROPIC_WEB_SEARCH_MAX_USES = 5;
export const ANTHROPIC_WEB_FETCH_MAX_USES = 5;
/** Web 取得の本文の上限 (`max_content_tokens`)。 PDF などの文字でない中身にはかからない (API の仕様)。 */
export const CONSULT_WEB_FETCH_MAX_CONTENT_TOKENS = 10_000;
const MAX_TOKENS = ANTHROPIC_MAX_TOKENS;

/** サーバー側の道具の回数 (0 なら渡さない)。 */
export interface ServerToolAllowance {
  webSearch: number;
  webFetch: number;
}

/** 道具の設定から、 回数を減らす前の回数を決める。 */
export function fullAllowance(serverTools: ConsultServerTools): ServerToolAllowance {
  return { webSearch: ANTHROPIC_WEB_SEARCH_MAX_USES, webFetch: serverTools.webFetch ? ANTHROPIC_WEB_FETCH_MAX_USES : 0 };
}

type Block = Record<string, unknown> & { type: string };
interface MessageParam { role: "user" | "assistant"; content: string | Block[] }

/** 履歴の 1 発言を Messages API の content にする (純関数)。 画像・PDF を先に、 本文を後に置く。 */
export function anthropicContentOf(turn: ConsultTurn): string | Block[] {
  if (turn.role === "assistant" || turn.attachments.length === 0) return turn.text;
  const blocks: Block[] = [];
  const notes: string[] = [];
  for (const part of turn.attachments) {
    if (part.kind === "image") {
      blocks.push({ type: "image", source: { type: "base64", media_type: part.mediaType, data: part.base64 } });
    } else if (part.kind === "pdf") {
      blocks.push({ type: "document", title: part.name, source: { type: "base64", media_type: "application/pdf", data: part.base64 } });
    } else {
      const note = consultAttachmentText(part);
      if (note) notes.push(note);
    }
  }
  blocks.push({ type: "text", text: [turn.text, ...notes].join("\n\n") });
  return blocks;
}

/** 道具の一覧 (純関数)。 サーバー側の道具は宣言だけで、 実行は Anthropic 側。 */
export function anthropicTools(
  ccTools: readonly ConsultCcTool[],
  serverTools: ConsultServerTools,
  allowance: ServerToolAllowance = fullAllowance(serverTools),
): Record<string, unknown>[] {
  return [
    ...(allowance.webSearch > 0 ? [{ type: "web_search_20260318", name: "web_search", max_uses: allowance.webSearch, allowed_callers: ["direct"] }] : []),
    ...(serverTools.webFetch && allowance.webFetch > 0 ? [{
      type: "web_fetch_20260318",
      name: "web_fetch",
      max_uses: allowance.webFetch,
      max_content_tokens: CONSULT_WEB_FETCH_MAX_CONTENT_TOKENS,
      allowed_callers: ["direct"],
      url_sources: { client_tool_results: { type: "none" } },
      ...(serverTools.webFetchAllowedDomains ? { allowed_domains: [...serverTools.webFetchAllowedDomains] } : {}),
    }] : []),
    ...ccTools.map((tool) => ({ name: tool.name, description: tool.description, input_schema: tool.inputSchema, strict: true })),
  ];
}

export function anthropicRequestBody(input: {
  model: string;
  effort: string;
  system: string;
  messages: readonly MessageParam[];
  ccTools: readonly ConsultCcTool[];
  serverTools: ConsultServerTools;
  allowance?: ServerToolAllowance;
  endUserId?: string | null;
}): Record<string, unknown> {
  return {
    model: input.model,
    max_tokens: MAX_TOKENS,
    system: input.system,
    thinking: { type: "adaptive" },
    output_config: { effort: input.effort },
    cache_control: { type: "ephemeral" },
    fallbacks: "default",
    tools: anthropicTools(input.ccTools, input.serverTools, input.allowance),
    ...(input.endUserId ? { metadata: { user_id: input.endUserId } } : {}),
    messages: input.messages,
  };
}

/** 送り直してよい種類 (最後の fallback より前)。 これ以外 (thinking・tool_use・不明な種類) は落とす。 */
const ECHOABLE_BEFORE_FALLBACK = new Set(["text", "server_tool_use", "fallback"]);

/**
 * 応答の content を次の呼び出しの assistant として送り直せる形にする (純関数)。
 * サーバー側の切り替え (fallback) が起きていれば、 最後の `fallback` ブロックより前の thinking / redacted_thinking /
 * tool_use・対になっていない server_tool_use・不明な種類を落とす。 fallback ブロックと、 それより後ろはそのまま。
 */
export function echoableAssistantBlocks(blocks: readonly Block[]): Block[] {
  let boundary = -1;
  for (let i = blocks.length - 1; i >= 0; i -= 1) {
    if (blocks[i]!.type === "fallback") { boundary = i; break; }
  }
  if (boundary < 0) return [...blocks];
  const before = blocks.slice(0, boundary);
  const resultIds = new Set(before
    .filter((b) => b.type.endsWith("_tool_result") && typeof b.tool_use_id === "string")
    .map((b) => b.tool_use_id as string));
  const keptServerUses = new Set(before
    .filter((b) => b.type === "server_tool_use" && typeof b.id === "string" && resultIds.has(b.id))
    .map((b) => b.id as string));
  const kept = before.filter((b) => {
    if (b.type === "server_tool_use") return keptServerUses.has(b.id as string);
    if (b.type.endsWith("_tool_result") && b.type !== "tool_result") return keptServerUses.has(b.tool_use_id as string);
    return ECHOABLE_BEFORE_FALLBACK.has(b.type);
  });
  return [...kept, ...blocks.slice(boundary)];
}

/** 1 回の呼び出しの応答の usage (純関数)。 usage が無い・壊れていれば null。 */
export function anthropicUsageOf(usage: unknown): ConsultUsage | null {
  if (!usage || typeof usage !== "object") return null;
  const u = usage as Record<string, unknown>;
  const num = (value: unknown) => (typeof value === "number" && Number.isFinite(value) && value >= 0 ? Math.floor(value) : 0);
  const server = u.server_tool_use && typeof u.server_tool_use === "object" ? u.server_tool_use as Record<string, unknown> : {};
  const creation = u.cache_creation && typeof u.cache_creation === "object" ? u.cache_creation as Record<string, unknown> : {};
  const cacheWrite = num(u.cache_creation_input_tokens);
  return {
    inputTokens: num(u.input_tokens),
    outputTokens: num(u.output_tokens),
    cacheReadTokens: num(u.cache_read_input_tokens),
    cacheWriteTokens: cacheWrite,
    // 内訳が無ければ 5 分として数える (要求は 5 分のキャッシュしか使わない)。
    cacheWrite1hTokens: Math.min(cacheWrite, num(creation.ephemeral_1h_input_tokens)),
    webSearchRequests: num(server.web_search_requests),
    webFetchRequests: num(server.web_fetch_requests),
    requests: 1,
  };
}

function blocksOf(body: unknown): Block[] {
  const content = body && typeof body === "object" ? (body as { content?: unknown }).content : null;
  return Array.isArray(content) ? content.filter((b): b is Block => !!b && typeof b === "object" && typeof (b as Block).type === "string") : [];
}

function textOf(blocks: readonly Block[]): string {
  return blocks.filter((b) => b.type === "text" && typeof b.text === "string").map((b) => b.text as string).join("");
}

async function runCcTool(tools: readonly ConsultCcTool[], block: Block, signal: AbortSignal): Promise<Block> {
  const tool = tools.find((t) => t.name === block.name);
  const result = tool
    ? await tool.run(block.input, signal).catch(() => ({ text: "道具の実行に失敗しました。", isError: true }))
    : { text: "この道具は使えません。", isError: true };
  return { type: "tool_result", tool_use_id: block.id, content: result.text, ...(result.isError ? { is_error: true } : {}) };
}

export function createAnthropicConsultClient(config: {
  apiKey: string;
  model: string;
  effort: string;
  fetcher?: ConsultFetch;
}): ConsultModelClient {
  if (!config.apiKey.trim()) throw new Error("anthropic consult client requires the organization API key");
  const headers = {
    "x-api-key": config.apiKey,
    "anthropic-version": ANTHROPIC_VERSION,
    "anthropic-beta": ANTHROPIC_FALLBACK_BETA,
  };
  return {
    vendor: "anthropic",
    model: config.model,
    async runTurn(request: ConsultModelRequest): Promise<ConsultTurnOutcome> {
      const usage = emptyUsage();
      const messages: MessageParam[] = request.turns.map((turn) => ({ role: turn.role, content: anthropicContentOf(turn) }));
      let servedBy = config.model;
      // 道具の回数はターンの最初の予約で決め、 ターンの中では変えない。
      let allowance: ServerToolAllowance = fullAllowance(request.serverTools);
      const bodyFor = (current: ServerToolAllowance) => anthropicRequestBody({
        model: config.model, effort: config.effort, system: request.system, messages, ccTools: request.tools, serverTools: request.serverTools,
        allowance: current, endUserId: request.endUserId,
      });
      for (let i = 0; i < ANTHROPIC_MAX_REQUESTS_PER_TURN; i += 1) {
        const reservation = await request.meter.reserve({
          parts: await requestEstimateParts(bodyFor(allowance)),
          maxOutputTokens: MAX_TOKENS,
          webSearchUses: allowance.webSearch,
          webFetch: allowance.webFetch > 0 ? { uses: allowance.webFetch, maxContentTokens: CONSULT_WEB_FETCH_MAX_CONTENT_TOKENS } : null,
          reducible: i === 0,
        });
        if (!reservation.ok) return { kind: "budget", reason: reservation.reason, usage, model: servedBy };
        allowance = { webSearch: reservation.webSearchUses, webFetch: reservation.webFetchUses };
        let result;
        try {
          result = await postConsultJson({
            url: ANTHROPIC_MESSAGES_URL,
            headers,
            body: bodyFor(allowance),
            signal: request.signal,
            ...(config.fetcher ? { fetcher: config.fetcher } : {}),
          });
        } catch (error) {
          await request.meter.settle(reservation.ticket, { usage: null, model: servedBy });
          return { kind: "error", detail: request.signal.aborted ? "aborted" : `network:${(error as Error).name}`, usage, model: servedBy };
        }
        if (result.status < 200 || result.status >= 300) {
          await request.meter.settle(reservation.ticket, { usage: null, model: servedBy });
          return { kind: "error", detail: consultHttpErrorDetail(result), usage, model: servedBy };
        }
        const body = result.body as { stop_reason?: unknown; usage?: unknown; model?: unknown };
        if (typeof body.model === "string") servedBy = body.model;
        const callUsage = anthropicUsageOf(body.usage);
        await request.meter.settle(reservation.ticket, { usage: callUsage, model: servedBy });
        addConsultUsage(usage, callUsage ?? { ...emptyUsage(), requests: 1 });
        const blocks = blocksOf(body);
        if (body.stop_reason === "refusal") return { kind: "refusal", usage, model: servedBy };
        if (body.stop_reason === "pause_turn") {
          messages.push({ role: "assistant", content: echoableAssistantBlocks(blocks) });
          continue;
        }
        if (body.stop_reason === "tool_use") {
          const echoed = echoableAssistantBlocks(blocks);
          const calls = echoed.filter((b) => b.type === "tool_use");
          if (calls.length === 0) return { kind: "error", detail: "tool_use_without_call", usage, model: servedBy };
          messages.push({ role: "assistant", content: echoed });
          const results = await Promise.all(calls.map((call) => runCcTool(request.tools, call, request.signal)));
          messages.push({ role: "user", content: results });
          continue;
        }
        // 回答は最後の呼び出しの文だけ (道具を使う前の前置きは入れない)。
        const answer = textOf(blocks).trim();
        if (!answer) return { kind: "error", detail: `empty_answer:${String(body.stop_reason)}`, usage, model: servedBy };
        return {
          kind: "answer",
          text: body.stop_reason === "max_tokens" ? `${answer}\n\n(回答が長さの上限で途切れました)` : answer,
          usage,
          model: servedBy,
        };
      }
      return { kind: "error", detail: "turn_request_limit", usage, model: servedBy };
    },
  };
}
