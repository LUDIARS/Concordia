/**
 * 相談を OpenAI Responses API (`POST /v1/responses`) で 1 ターン動かす (adapter)。
 *
 * - 認証は組織名義のキー (`CONCORDIA_OPENAI_API_KEY`) だけ。 呼び出し側がキーを渡す。
 * - モデルは役割表の codex `astra` (相談が従来使っていたモデル)、 reasoning の effort は medium。
 * - 道具: サーバー側の Web 検索 (`web_search`) と Cc 側の道具 (fetch_link を function として渡す)。
 *   ローカルのファイル・シェルの道具は渡さない。 Web 検索の検索語はモデルが相談の内容から作るので、 相談の内容が
 *   OpenAI の検索に渡る (spec §6)。
 * - この経路は実キーでの確認が済むまで設定で閉じている (CONCORDIA_CONSULT_OPENAI_ENABLED。 consult-api-config.ts)。
 * - 回答は最後の呼び出しの文だけを使う。
 * - 会話は OpenAI 側に保存させない (`store: false`)。 履歴は Cc が毎回送る。 同じターンの中の道具の往復では、
 *   応答の出力 (reasoning は暗号化した中身 `reasoning.encrypted_content`) をそのまま入力へ戻す。
 * SDK (`openai`) は依存に無いので fetch で呼ぶ。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §5
 */
import { consultAttachmentText } from "./consult-api-attachment-text.js";
import { consultHttpErrorDetail, postConsultJson, type ConsultFetch } from "./consult-api-http.js";
import {
  emptyUsage,
  type ConsultCcTool,
  type ConsultModelClient,
  type ConsultModelRequest,
  type ConsultTurn,
  type ConsultTurnOutcome,
  type ConsultUsage,
} from "./consult-api-types.js";

export const OPENAI_RESPONSES_URL = "https://api.openai.com/v1/responses";
export const OPENAI_MAX_REQUESTS_PER_TURN = 8;
const MAX_OUTPUT_TOKENS = 16_000;

type Item = Record<string, unknown>;

/** 履歴の 1 発言を Responses API の入力にする (純関数)。 */
export function openAiInputOf(turn: ConsultTurn): Item {
  if (turn.role === "assistant") return { role: "assistant", content: turn.text };
  const content: Item[] = [];
  const notes: string[] = [];
  for (const part of turn.attachments) {
    if (part.kind === "image") {
      content.push({ type: "input_image", image_url: `data:${part.mediaType};base64,${part.base64}` });
    } else if (part.kind === "pdf") {
      content.push({ type: "input_file", filename: part.name, file_data: `data:application/pdf;base64,${part.base64}` });
    } else {
      const note = consultAttachmentText(part);
      if (note) notes.push(note);
    }
  }
  content.push({ type: "input_text", text: [turn.text, ...notes].join("\n\n") });
  return { role: "user", content };
}

export function openAiTools(ccTools: readonly ConsultCcTool[]): Item[] {
  return [
    { type: "web_search" },
    ...ccTools.map((tool) => ({ type: "function", name: tool.name, description: tool.description, parameters: tool.inputSchema, strict: true })),
  ];
}

export function openAiRequestBody(input: {
  model: string;
  effort: string;
  system: string;
  input: readonly Item[];
  ccTools: readonly ConsultCcTool[];
}): Record<string, unknown> {
  return {
    model: input.model,
    instructions: input.system,
    input: input.input,
    tools: openAiTools(input.ccTools),
    reasoning: { effort: input.effort },
    store: false,
    include: ["reasoning.encrypted_content"],
    max_output_tokens: MAX_OUTPUT_TOKENS,
  };
}

function addUsage(total: ConsultUsage, body: { usage?: unknown; output?: unknown }): void {
  total.requests += 1;
  const num = (value: unknown) => (typeof value === "number" && Number.isFinite(value) ? value : 0);
  const usage = body.usage && typeof body.usage === "object" ? body.usage as Record<string, unknown> : {};
  const details = usage.input_tokens_details && typeof usage.input_tokens_details === "object"
    ? usage.input_tokens_details as Record<string, unknown> : {};
  const cached = num(details.cached_tokens);
  total.inputTokens += Math.max(0, num(usage.input_tokens) - cached);
  total.cacheReadTokens += cached;
  total.outputTokens += num(usage.output_tokens);
  total.webSearchRequests += outputItems(body).filter((item) => item.type === "web_search_call").length;
}

function outputItems(body: { output?: unknown }): Item[] {
  return Array.isArray(body.output) ? body.output.filter((item): item is Item => !!item && typeof item === "object") : [];
}

function messageParts(items: readonly Item[]): Item[] {
  return items.filter((item) => item.type === "message")
    .flatMap((item) => (Array.isArray(item.content) ? item.content as Item[] : []));
}

async function runCcTool(tools: readonly ConsultCcTool[], call: Item, signal: AbortSignal): Promise<Item> {
  const tool = tools.find((t) => t.name === call.name);
  let input: unknown = null;
  try { input = typeof call.arguments === "string" ? JSON.parse(call.arguments) as unknown : null; } catch { input = null; }
  const result = !tool
    ? { text: "この道具は使えません。", isError: true }
    : input === null
      ? { text: "道具の引数を読めませんでした。", isError: true }
      : await tool.run(input, signal).catch(() => ({ text: "道具の実行に失敗しました。", isError: true }));
  return { type: "function_call_output", call_id: call.call_id, output: result.text };
}

export function createOpenAiConsultClient(config: {
  apiKey: string;
  model: string;
  effort: string;
  fetcher?: ConsultFetch;
}): ConsultModelClient {
  if (!config.apiKey.trim()) throw new Error("openai consult client requires the organization API key");
  const headers = { authorization: `Bearer ${config.apiKey}` };
  return {
    vendor: "openai",
    model: config.model,
    async runTurn(request: ConsultModelRequest): Promise<ConsultTurnOutcome> {
      const usage = emptyUsage();
      const input: Item[] = request.turns.map(openAiInputOf);
      for (let i = 0; i < OPENAI_MAX_REQUESTS_PER_TURN; i += 1) {
        let result;
        try {
          result = await postConsultJson({
            url: OPENAI_RESPONSES_URL,
            headers,
            body: openAiRequestBody({ model: config.model, effort: config.effort, system: request.system, input, ccTools: request.tools }),
            signal: request.signal,
            ...(config.fetcher ? { fetcher: config.fetcher } : {}),
          });
        } catch (error) {
          return { kind: "error", detail: request.signal.aborted ? "aborted" : `network:${(error as Error).name}`, usage, model: config.model };
        }
        if (result.status < 200 || result.status >= 300) {
          return { kind: "error", detail: consultHttpErrorDetail(result), usage, model: config.model };
        }
        const body = (result.body ?? {}) as { status?: unknown; output?: unknown; usage?: unknown; incomplete_details?: { reason?: unknown } | null };
        addUsage(usage, body);
        const items = outputItems(body);
        const parts = messageParts(items);
        if (parts.some((part) => part.type === "refusal")) return { kind: "refusal", usage, model: config.model };
        const text = parts.filter((part) => part.type === "output_text" && typeof part.text === "string").map((part) => part.text as string).join("");
        const calls = items.filter((item) => item.type === "function_call");
        if (calls.length > 0 && body.status === "completed") {
          input.push(...items);
          input.push(...await Promise.all(calls.map((call) => runCcTool(request.tools, call, request.signal))));
          continue;
        }
        // 回答は最後の呼び出しの文だけ (道具を使う前の前置きは入れない)。
        const answer = text.trim();
        if (body.status === "failed") return { kind: "error", detail: "response_failed", usage, model: config.model };
        if (!answer) {
          const reason = typeof body.incomplete_details?.reason === "string" ? body.incomplete_details.reason : String(body.status);
          return { kind: "error", detail: `empty_answer:${reason}`, usage, model: config.model };
        }
        return {
          kind: "answer",
          text: body.status === "incomplete" ? `${answer}\n\n(回答が長さの上限で途切れました)` : answer,
          usage,
          model: config.model,
        };
      }
      return { kind: "error", detail: "turn_request_limit", usage, model: config.model };
    },
  };
}
