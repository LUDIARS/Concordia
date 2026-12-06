import { describe, expect, it, vi } from "vitest";
import {
  createAnthropicConsultClient,
  anthropicContentOf,
  anthropicTools,
  echoableAssistantBlocks,
  ANTHROPIC_MESSAGES_URL,
} from "./anthropic-consult-client.js";
import { createOpenAiConsultClient, openAiInputOf, OPENAI_RESPONSES_URL } from "./openai-consult-client.js";
import { decodeTextAttachment, looksLikePdf, readConsultAttachments, sniffImageType } from "./consult-api-attachments.js";
import type { ConsultCcTool, ConsultTurn } from "./consult-api-types.js";

const KEY = "test-placeholder-key-0001";

function scripted(responses: { status?: number; body: unknown }[]) {
  const requests: { url: string; headers: Record<string, string>; body: Record<string, unknown> }[] = [];
  const fetcher = vi.fn(async (url: string, init: RequestInit) => {
    requests.push({
      url,
      headers: { ...(init.headers as Record<string, string>) },
      body: JSON.parse(String(init.body)) as Record<string, unknown>,
    });
    const next = responses.shift();
    if (!next) throw new Error("no scripted response");
    return new Response(JSON.stringify(next.body), { status: next.status ?? 200, headers: { "content-type": "application/json" } });
  });
  return { requests, fetcher };
}

const turns: ConsultTurn[] = [{ role: "user", text: "質問", attachments: [] }];
const signal = () => new AbortController().signal;
const serverTools = { webFetch: true, webFetchAllowedDomains: null };

function fetchTool(): ConsultCcTool & { run: ReturnType<typeof vi.fn> } {
  return {
    name: "fetch_link",
    description: "公開リンクを読む",
    inputSchema: { type: "object", properties: { url: { type: "string" } }, required: ["url"], additionalProperties: false },
    run: vi.fn(async () => ({ text: "ページの本文", isError: false })),
  };
}

describe("anthropic consult client", () => {
  it("pause_turn は応答をそのまま足して送り直し、 Cc 側の道具の結果を tool_result で返す", async () => {
    const api = scripted([
      { body: { stop_reason: "pause_turn", content: [{ type: "server_tool_use", id: "s1", name: "web_search", input: {} }], usage: { input_tokens: 3, output_tokens: 1, server_tool_use: { web_search_requests: 1 } } } },
      { body: { stop_reason: "tool_use", content: [{ type: "tool_use", id: "t1", name: "fetch_link", input: { url: "https://example.test" } }], usage: { input_tokens: 2, output_tokens: 1 } } },
      { body: { stop_reason: "end_turn", model: "claude-opus-5-5", content: [{ type: "text", text: "答え" }], usage: { input_tokens: 1, output_tokens: 4, cache_read_input_tokens: 7 } } },
    ]);
    const tool = fetchTool();
    const client = createAnthropicConsultClient({ apiKey: KEY, model: "claude-opus-5-5", effort: "medium", fetcher: api.fetcher });
    const outcome = await client.runTurn({ system: "sys", turns, tools: [tool], serverTools, signal: signal() });
    expect(outcome).toMatchObject({ kind: "answer", text: "答え", model: "claude-opus-5-5" });
    expect(outcome.usage).toMatchObject({ requests: 3, inputTokens: 6, outputTokens: 6, cacheReadTokens: 7, webSearchRequests: 1 });
    expect(api.requests[0]).toMatchObject({ url: ANTHROPIC_MESSAGES_URL, headers: { "x-api-key": KEY, "anthropic-version": "2023-06-01" } });
    expect(api.requests[0]!.body).toMatchObject({ thinking: { type: "adaptive" }, output_config: { effort: "medium" }, fallbacks: "default" });
    const second = api.requests[1]!.body.messages as { role: string; content: unknown }[];
    expect(second).toHaveLength(2);
    expect(second[1]).toMatchObject({ role: "assistant" });
    expect(tool.run).toHaveBeenCalledWith({ url: "https://example.test" }, expect.anything());
    const third = api.requests[2]!.body.messages as { role: string; content: unknown }[];
    expect(third.at(-1)).toEqual({ role: "user", content: [{ type: "tool_result", tool_use_id: "t1", content: "ページの本文" }] });
  });

  it("サーバー側の道具は直接の呼び出しだけ。 Web 取得は Cc 側の道具の結果の URL を取らず、 ドメインを絞れ、 外せる", () => {
    const tools = anthropicTools([], { webFetch: true, webFetchAllowedDomains: ["example.com"] });
    expect(tools[0]).toMatchObject({ type: "web_search_20260318", allowed_callers: ["direct"] });
    expect(tools[1]).toEqual({
      type: "web_fetch_20260318", name: "web_fetch", max_uses: 5, allowed_callers: ["direct"],
      url_sources: { client_tool_results: { type: "none" } }, allowed_domains: ["example.com"],
    });
    expect(anthropicTools([], { webFetch: true, webFetchAllowedDomains: null })[1]).not.toHaveProperty("allowed_domains");
    expect(anthropicTools([], { webFetch: false, webFetchAllowedDomains: ["example.com"] }).map((t) => t.name)).toEqual(["web_search"]);
  });

  it("回答は最後の呼び出しの文だけを使う (道具の前の前置きは入れない)", async () => {
    const api = scripted([
      { body: { stop_reason: "tool_use", content: [{ type: "text", text: "調べます" }, { type: "tool_use", id: "t1", name: "fetch_link", input: { url: "https://example.test" } }], usage: {} } },
      { body: { stop_reason: "end_turn", content: [{ type: "text", text: "答え" }], usage: {} } },
    ]);
    const outcome = await createAnthropicConsultClient({ apiKey: KEY, model: "m", effort: "medium", fetcher: api.fetcher })
      .runTurn({ system: "s", turns, tools: [fetchTool()], serverTools, signal: signal() });
    expect(outcome).toMatchObject({ kind: "answer", text: "答え" });
  });

  it("切り替え (fallback) の後に送り直すときは、 最後の fallback より前の thinking・tool_use・対の無い server_tool_use を落とす", () => {
    const blocks = [
      { type: "thinking", thinking: "x", signature: "sig" },
      { type: "redacted_thinking", data: "y" },
      { type: "text", text: "前半" },
      { type: "server_tool_use", id: "s1", name: "web_search", input: {} },
      { type: "web_search_tool_result", tool_use_id: "s1", content: [] },
      { type: "server_tool_use", id: "s2", name: "web_fetch", input: {} },
      { type: "tool_use", id: "t0", name: "fetch_link", input: {} },
      { type: "mystery_internal" },
      { type: "fallback", from: "a", to: "b" },
      { type: "thinking", thinking: "after", signature: "sig2" },
      { type: "tool_use", id: "t1", name: "fetch_link", input: { url: "https://example.test" } },
    ];
    expect(echoableAssistantBlocks(blocks).map((b) => b.type)).toEqual([
      "text", "server_tool_use", "web_search_tool_result", "fallback", "thinking", "tool_use",
    ]);
    const plain = [{ type: "thinking", thinking: "x", signature: "s" }, { type: "text", text: "a" }];
    expect(echoableAssistantBlocks(plain)).toEqual(plain);
  });

  it("切り替えの後の tool_use の往復では、 落とした tool_use を実行せず、 送り直す内容からも外す", async () => {
    const api = scripted([
      { body: { stop_reason: "tool_use", content: [
        { type: "tool_use", id: "t0", name: "fetch_link", input: { url: "https://before.test" } },
        { type: "fallback", from: "a", to: "b" },
        { type: "tool_use", id: "t1", name: "fetch_link", input: { url: "https://after.test" } },
      ], usage: {} } },
      { body: { stop_reason: "end_turn", content: [{ type: "text", text: "答え" }], usage: {} } },
    ]);
    const tool = fetchTool();
    await createAnthropicConsultClient({ apiKey: KEY, model: "m", effort: "medium", fetcher: api.fetcher })
      .runTurn({ system: "s", turns, tools: [tool], serverTools, signal: signal() });
    expect(tool.run).toHaveBeenCalledTimes(1);
    expect(tool.run).toHaveBeenCalledWith({ url: "https://after.test" }, expect.anything());
    const resent = api.requests[1]!.body.messages as { role: string; content: { type: string; id?: string }[] }[];
    expect(resent[1]!.content.map((b) => b.id ?? b.type)).toEqual(["fallback", "t1"]);
    expect(resent[2]!.content).toEqual([{ type: "tool_result", tool_use_id: "t1", content: "ページの本文" }]);
  });

  it("refusal は拒否、 HTTP の失敗はキーを含まない識別子で返す", async () => {
    const refusal = scripted([{ body: { stop_reason: "refusal", content: [], usage: {} } }]);
    expect(await createAnthropicConsultClient({ apiKey: KEY, model: "m", effort: "medium", fetcher: refusal.fetcher })
      .runTurn({ system: "s", turns, tools: [], serverTools, signal: signal() })).toMatchObject({ kind: "refusal" });
    const failed = scripted([{ status: 401, body: { type: "error", error: { type: "authentication_error", message: `bad key ${KEY}` } } }]);
    const outcome = await createAnthropicConsultClient({ apiKey: KEY, model: "m", effort: "medium", fetcher: failed.fetcher })
      .runTurn({ system: "s", turns, tools: [], serverTools, signal: signal() });
    expect(outcome).toMatchObject({ kind: "error" });
    expect(JSON.stringify(outcome)).not.toContain(KEY);
  });

  it("キーが無ければ作らない", () => {
    expect(() => createAnthropicConsultClient({ apiKey: " ", model: "m", effort: "medium" })).toThrow();
  });

  it("画像・PDF を本文の前に、 テキストの添付は本文の後ろに添える", () => {
    const content = anthropicContentOf({
      role: "user", text: "見て", attachments: [
        { kind: "image", name: "a.png", mediaType: "image/png", base64: "QUJD" },
        { kind: "text", name: "b.txt", text: "メモ", truncated: false },
      ],
    }) as { type: string; text?: string }[];
    expect(content.map((b) => b.type)).toEqual(["image", "text"]);
    expect(content[1]!.text).toContain("メモ");
  });
});

describe("openai consult client", () => {
  it("function_call を実行して function_call_output を返し、 store=false で送る", async () => {
    const api = scripted([
      { body: { status: "completed", output: [{ type: "function_call", call_id: "c1", name: "fetch_link", arguments: "{\"url\":\"https://example.test\"}" }], usage: { input_tokens: 5, output_tokens: 1 } } },
      { body: { status: "completed", output: [{ type: "web_search_call" }, { type: "message", content: [{ type: "output_text", text: "答え" }] }], usage: { input_tokens: 4, output_tokens: 2, input_tokens_details: { cached_tokens: 3 } } } },
    ]);
    const tool = fetchTool();
    const outcome = await createOpenAiConsultClient({ apiKey: KEY, model: "gpt-x", effort: "medium", fetcher: api.fetcher })
      .runTurn({ system: "sys", turns, tools: [tool], serverTools, signal: signal() });
    expect(outcome).toMatchObject({ kind: "answer", text: "答え" });
    expect(outcome.usage).toMatchObject({ requests: 2, inputTokens: 6, cacheReadTokens: 3, outputTokens: 3, webSearchRequests: 1 });
    expect(api.requests[0]).toMatchObject({ url: OPENAI_RESPONSES_URL, headers: { authorization: `Bearer ${KEY}` } });
    expect(api.requests[0]!.body).toMatchObject({ store: false, reasoning: { effort: "medium" }, instructions: "sys" });
    expect((api.requests[1]!.body.input as { type?: string }[]).at(-1)).toEqual({ type: "function_call_output", call_id: "c1", output: "ページの本文" });
  });

  it("refusal は拒否、 failed は失敗", async () => {
    const refusal = scripted([{ body: { status: "completed", output: [{ type: "message", content: [{ type: "refusal", refusal: "no" }] }] } }]);
    expect(await createOpenAiConsultClient({ apiKey: KEY, model: "gpt-x", effort: "medium", fetcher: refusal.fetcher })
      .runTurn({ system: "s", turns, tools: [], serverTools, signal: signal() })).toMatchObject({ kind: "refusal" });
    const failed = scripted([{ body: { status: "failed", output: [] } }]);
    expect(await createOpenAiConsultClient({ apiKey: KEY, model: "gpt-x", effort: "medium", fetcher: failed.fetcher })
      .runTurn({ system: "s", turns, tools: [], serverTools, signal: signal() })).toMatchObject({ kind: "error", detail: "response_failed" });
  });

  it("画像は data URL、 PDF は input_file で渡す", () => {
    const input = openAiInputOf({ role: "user", text: "見て", attachments: [
      { kind: "image", name: "a.png", mediaType: "image/png", base64: "QUJD" },
      { kind: "pdf", name: "b.pdf", base64: "UERG" },
    ] }) as { content: { type: string }[] };
    expect(input.content.map((c) => c.type)).toEqual(["input_image", "input_file", "input_text"]);
  });
});

describe("readConsultAttachments", () => {
  const dir = "/tmp/t/concordia-consult-attachments/111111111";
  const ports = (files: Record<string, string | Buffer>) => ({
    size: async (path: string) => {
      const value = files[path.replace(/\\/g, "/")];
      if (value === undefined) throw new Error("ENOENT");
      return Buffer.byteLength(value);
    },
    readFile: async (path: string) => Buffer.from(files[path.replace(/\\/g, "/")]!),
  });
  const png = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 1, 2]);

  it("置き場所の中の添付だけ読み、 外のパス・上の階層・無いファイルは読まない", async () => {
    const text = [
      `- ${dir}/note.txt (元の名前: メモ.txt)`,
      `- ${dir}/shot.png`,
      `- ${dir}/gone.txt`,
      `- /etc/passwd.txt`,
      `- ${dir}/../other/secret.txt`,
    ].join("\n");
    const parts = await readConsultAttachments(text, dir, { remaining: 1000 }, ports({
      [`${dir}/note.txt`]: "メモ", [`${dir}/shot.png`]: png, "/etc/passwd.txt": "x", "/tmp/t/concordia-consult-attachments/other/secret.txt": "x",
    }));
    expect(parts.map((p) => [p.kind, p.name])).toEqual([["text", "note.txt"], ["image", "shot.png"], ["missing", "gone.txt"]]);
  });

  it("合計の上限を超えた添付は外してその旨を残す。 置き場所が無ければ何も添えない", async () => {
    const parts = await readConsultAttachments(`- ${dir}/big.txt`, dir, { remaining: 2 }, ports({ [`${dir}/big.txt`]: "12345" }));
    expect(parts).toEqual([expect.objectContaining({ kind: "missing", name: "big.txt" })]);
    expect(await readConsultAttachments(`- ${dir}/big.txt`, null, { remaining: 100 })).toEqual([]);
  });

  it("種類は中身でも確かめる (拡張子と中身が合わない・文字に NUL がある添付は添えない)", async () => {
    const text = [`- ${dir}/fake.png`, `- ${dir}/fake.pdf`, `- ${dir}/bin.txt`, `- ${dir}/real.png`].join("\n");
    const parts = await readConsultAttachments(text, dir, { remaining: 1000 }, ports({
      [`${dir}/fake.png`]: "not an image", [`${dir}/fake.pdf`]: "plain", [`${dir}/bin.txt`]: Buffer.from([0x41, 0x00, 0x42]),
      [`${dir}/real.png`]: png,
    }));
    expect(parts.map((p) => p.kind)).toEqual(["missing", "missing", "missing", "image"]);
    expect(sniffImageType(Buffer.from([0xff, 0xd8, 0xff, 0xe0]))).toBe("image/jpeg");
    expect(sniffImageType(Buffer.from("RIFF0000WEBP"))).toBe("image/webp");
    expect(looksLikePdf(Buffer.from("%PDF-1.7"))).toBe(true);
    expect(decodeTextAttachment(Buffer.from([0xc3, 0x28]))).toBeNull();
    expect(decodeTextAttachment(Buffer.from("日本語"))).toBe("日本語");
  });
});
