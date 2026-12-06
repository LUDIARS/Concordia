import { describe, expect, it } from "vitest";
import {
  CONSULT_INTAKE_UNVERIFIED,
  CONSULT_REQUESTER_BLOCKED,
  CONSULT_REQUESTER_UNVERIFIED,
  consultAcceptance,
  parseBlockedRequesters,
  rosterEntryCurated,
} from "./consult-api-requester.js";
import { consultTurnAllowed, CONSULT_API_DEFAULT_LIMITS, estimateTokens, startOfUtcDayMs, trimConsultHistory } from "./consult-api-limits.js";
import {
  consultApiLimitsFromEnv,
  consultOpenAiEnabledFromEnv,
  consultWebFetchAllowedDomainsFromEnv,
  openAiConsultPriceFromEnv,
} from "./consult-api-config.js";
import {
  CONSULT_ANTHROPIC_DEFAULT_MODEL,
  CONSULT_ANTHROPIC_MODEL_ENV,
  CONSULT_API_MODEL_UNAVAILABLE,
  CONSULT_OPENAI_MODEL_ENV,
  explicitConsultApiTarget,
  resolveConsultApiTarget,
} from "./consult-api-model.js";
import { attachmentPathsInText, consultHistoryFromTranscript } from "./consult-api-history.js";
import { consultApiCostEntry, consultRequesterHash, consultTurnCostUsd } from "./consult-api-cost.js";
import { consultApiSessionMetadata, readConsultApiMetadata, registerConsultApiSession } from "./consult-api-session.js";
import { emptyUsage } from "./consult-api-types.js";
import { buildConsultApiSystemPrompt, consultApiRestriction } from "./consult-api-prompt.js";

describe("consultAcceptance (受ける範囲)", () => {
  const roster = (overrides: Partial<{ role: string; note: string; first_seen_at: number; updated_at: number }> = {}) => ({
    role: "staff", note: "", first_seen_at: 100, updated_at: 100, ...overrides,
  });
  const head = { platform: "discord" as const, requesterId: "1", subsidiaryId: null };
  const sub = { platform: "discord" as const, requesterId: "9", subsidiaryId: "sub-a" };
  const base = { blocked: false, authority: "other" as const, roster: null };

  it("本社の相談課は持ち主・信頼済み・人が手を入れた名簿の行だけを受ける", () => {
    expect(consultAcceptance({ ...base, intake: head, requestSubsidiaryId: null, authority: "owner" })).toEqual({ ok: true, scope: "head-office" });
    expect(consultAcceptance({ ...base, intake: head, requestSubsidiaryId: null, authority: "trusted" })).toEqual({ ok: true, scope: "head-office" });
    expect(consultAcceptance({ ...base, intake: head, requestSubsidiaryId: null, roster: roster({ note: "外部講師" }) }))
      .toEqual({ ok: true, scope: "head-office" });
    expect(consultAcceptance({ ...base, intake: head, requestSubsidiaryId: null, roster: roster() }))
      .toEqual({ ok: false, error: CONSULT_REQUESTER_UNVERIFIED });
  });

  it("子会社の相談課は、 その子会社の受付が確かめた依頼者なら組織外でも受ける", () => {
    expect(consultAcceptance({ ...base, intake: sub, requestSubsidiaryId: "sub-a" })).toEqual({ ok: true, scope: "subsidiary" });
    expect(consultAcceptance({ ...base, intake: sub, requestSubsidiaryId: "sub-b" })).toEqual({ ok: false, error: CONSULT_INTAKE_UNVERIFIED });
    expect(consultAcceptance({ ...base, intake: sub, requestSubsidiaryId: null })).toEqual({ ok: false, error: CONSULT_INTAKE_UNVERIFIED });
  });

  it("受付の控えが無ければ受けない。 止めた依頼者は持ち主でも受けない", () => {
    expect(consultAcceptance({ ...base, intake: null, requestSubsidiaryId: null, authority: "owner" }))
      .toEqual({ ok: false, error: CONSULT_INTAKE_UNVERIFIED });
    expect(consultAcceptance({ ...base, intake: head, requestSubsidiaryId: null, authority: "owner", blocked: true }))
      .toEqual({ ok: false, error: CONSULT_REQUESTER_BLOCKED });
    expect(consultAcceptance({ ...base, intake: sub, requestSubsidiaryId: "sub-a", blocked: true }))
      .toEqual({ ok: false, error: CONSULT_REQUESTER_BLOCKED });
  });

  it("env の止めた依頼者の一覧を読む (素の ID は discord)", () => {
    expect([...parseBlockedRequesters("111, slack:U1\n discord:222")]).toEqual(["discord:111", "slack:U1", "discord:222"]);
    expect(parseBlockedRequesters(undefined).size).toBe(0);
  });

  it("名簿は人が手を入れた行だけ数える (発言で自動に載った行は数えない)", () => {
    expect(rosterEntryCurated(roster())).toBe(false);
    expect(rosterEntryCurated(roster({ note: "外部講師" }))).toBe(true);
    expect(rosterEntryCurated(roster({ role: "executive" }))).toBe(true);
    expect(rosterEntryCurated(roster({ updated_at: 200 }))).toBe(true);
    expect(rosterEntryCurated(null)).toBe(false);
  });

});

describe("consult API limits", () => {
  const zero = { turns: 0, usd: 0, unpriced: 0 };
  const limits = CONSULT_API_DEFAULT_LIMITS;

  it("1 日・セッションの回数と費用の上限に達したら呼ばない。 計上できないターンがあれば呼ばない", () => {
    expect(consultTurnAllowed({ limits, daily: zero, session: zero })).toEqual({ ok: true });
    expect(consultTurnAllowed({ limits, daily: { ...zero, turns: limits.dailyTurns }, session: zero })).toEqual({ ok: false, reason: "daily_turns" });
    expect(consultTurnAllowed({ limits, daily: { ...zero, usd: limits.dailyUsd }, session: zero })).toEqual({ ok: false, reason: "daily_usd" });
    expect(consultTurnAllowed({ limits, daily: zero, session: { ...zero, turns: limits.sessionTurns } })).toEqual({ ok: false, reason: "session_turns" });
    expect(consultTurnAllowed({ limits, daily: zero, session: { ...zero, usd: limits.sessionUsd } })).toEqual({ ok: false, reason: "session_usd" });
    expect(consultTurnAllowed({ limits, daily: { ...zero, unpriced: 1 }, session: zero })).toEqual({ ok: false, reason: "uncountable" });
  });

  it("env で上限を変えられ、 不正な値は既定に戻す", () => {
    expect(consultApiLimitsFromEnv({})).toEqual(limits);
    expect(consultApiLimitsFromEnv({ CONCORDIA_CONSULT_DAILY_TURN_LIMIT: "3", CONCORDIA_CONSULT_DAILY_USD_LIMIT: "-1" }))
      .toMatchObject({ dailyTurns: 3, dailyUsd: limits.dailyUsd });
  });

  it("履歴は推定トークン数の上限まで古い方から落とし、 先頭を相談者の発言にそろえる", () => {
    const t = (role: "user" | "assistant", text: string) => ({ role, text, attachments: [] });
    const turns = [t("user", "あ".repeat(50)), t("assistant", "い".repeat(50)), t("user", "う".repeat(50)), t("assistant", "え".repeat(50)), t("user", "最新")];
    const trimmed = trimConsultHistory(turns, 120);
    expect(trimmed.turns.map((x) => x.text)).toEqual(["う".repeat(50), "え".repeat(50), "最新"]);
    expect(trimmed.dropped).toBe(2);
    expect(trimConsultHistory([t("user", "x".repeat(10_000))], 10).turns).toHaveLength(1);
    expect(estimateTokens("abcd日本")).toBe(3);
    expect(startOfUtcDayMs(86_400_000 * 3 + 5)).toBe(86_400_000 * 3);
  });

  it("OpenAI は既定で閉じ、 Web 取得のドメインと OpenAI の単価は env で決める", () => {
    expect(consultOpenAiEnabledFromEnv({})).toBe(false);
    expect(consultOpenAiEnabledFromEnv({ CONCORDIA_CONSULT_OPENAI_ENABLED: "true" })).toBe(true);
    expect(consultWebFetchAllowedDomainsFromEnv({})).toBeNull();
    expect(consultWebFetchAllowedDomainsFromEnv({ CONCORDIA_CONSULT_WEB_FETCH_ALLOWED_DOMAINS: "Example.com, bad domain, docs.example.org" }))
      .toEqual(["example.com", "docs.example.org"]);
    expect(openAiConsultPriceFromEnv({ CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK: "1" })).toBeNull();
    expect(openAiConsultPriceFromEnv({ CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK: "1", CONCORDIA_CONSULT_OPENAI_OUTPUT_USD_PER_MTOK: "4" }))
      .toEqual({ inputPerMtok: 1, cachedInputPerMtok: 1, outputPerMtok: 4, webSearchPer1k: null });
  });
});

describe("consult API target", () => {
  it("エンジニア等は Anthropic の Opus、 デザイナー・サウンドは OpenAI の Astra (effort medium)", () => {
    expect(resolveConsultApiTarget({ roleTitle: "エンジニア", env: {}, astraModel: "gpt-x", openAiEnabled: true }))
      .toEqual({ ok: true, target: { vendor: "anthropic", model: CONSULT_ANTHROPIC_DEFAULT_MODEL, effort: "medium" } });
    expect(resolveConsultApiTarget({ roleTitle: "サウンドクリエイター", env: {}, astraModel: "gpt-x", openAiEnabled: true }))
      .toEqual({ ok: true, target: { vendor: "openai", model: "gpt-x", effort: "medium" } });
  });

  it("env でモデルを差し替えられる。 Astra のモデルが決まらなければ起動しない", () => {
    expect(resolveConsultApiTarget({ roleTitle: null, env: { [CONSULT_ANTHROPIC_MODEL_ENV]: "claude-other" }, astraModel: null, openAiEnabled: true }))
      .toMatchObject({ ok: true, target: { model: "claude-other" } });
    expect(resolveConsultApiTarget({ roleTitle: "デザイナー", env: { [CONSULT_OPENAI_MODEL_ENV]: "gpt-y" }, astraModel: null, openAiEnabled: true }))
      .toMatchObject({ ok: true, target: { vendor: "openai", model: "gpt-y" } });
    expect(resolveConsultApiTarget({ roleTitle: "デザイナー", env: {}, astraModel: null, openAiEnabled: true }))
      .toEqual({ ok: false, error: CONSULT_API_MODEL_UNAVAILABLE });
    expect(resolveConsultApiTarget({ roleTitle: null, env: { [CONSULT_ANTHROPIC_MODEL_ENV]: "bad id; rm" }, astraModel: null, openAiEnabled: true }))
      .toMatchObject({ ok: true, target: { model: CONSULT_ANTHROPIC_DEFAULT_MODEL } });
  });

  it("OpenAI の経路を閉じていれば、 Astra の役職も Anthropic で動かす", () => {
    expect(resolveConsultApiTarget({ roleTitle: "デザイナー", env: {}, astraModel: "gpt-x", openAiEnabled: false }))
      .toMatchObject({ ok: true, target: { vendor: "anthropic" } });
  });

  it("明示した provider は claude → Anthropic、 codex → OpenAI。 CLI だけの接尾辞は外す。 それ以外は断る", () => {
    expect(explicitConsultApiTarget({ provider: "claude", modelId: "claude-opus-5-5[1m]" }))
      .toMatchObject({ ok: true, target: { vendor: "anthropic", model: "claude-opus-5-5" } });
    expect(explicitConsultApiTarget({ provider: "codex", modelId: "gpt-x" })).toMatchObject({ ok: true, target: { vendor: "openai" } });
    expect(explicitConsultApiTarget({ provider: "codex", modelId: null })).toEqual({ ok: false, error: CONSULT_API_MODEL_UNAVAILABLE });
    expect(explicitConsultApiTarget({ provider: "gemini", modelId: null })).toEqual({ ok: false, error: "consult_api_provider_unsupported: gemini" });
  });
});

describe("consultHistoryFromTranscript", () => {
  it("相談者の発言と最終回答だけを使い、 先頭を相談者にして同じ役の発言をまとめる", () => {
    const turns = consultHistoryFromTranscript([
      { kind: "text", payload: { role: "assistant", text: "前置き", phase: "final_answer" } },
      { kind: "text", payload: { role: "user", text: "質問 1" } },
      { kind: "text", payload: { role: "user", text: "補足" } },
      { kind: "thinking", payload: { text: "考え中" } },
      { kind: "text", payload: { role: "assistant", text: "途中経過" } },
      { kind: "text", payload: { role: "assistant", text: "回答 1", phase: "final_answer" } },
      { kind: "text", payload: { role: "user", text: "質問 2" } },
    ]);
    expect(turns).toEqual([
      { role: "user", text: "質問 1\n\n補足", attachments: [] },
      { role: "assistant", text: "回答 1", attachments: [] },
      { role: "user", text: "質問 2", attachments: [] },
    ]);
  });

  it("本文の添付の行から絶対パスだけを取り出す", () => {
    expect(attachmentPathsInText([
      "見てください",
      "- C:\\tmp\\a\\shot.png (元の名前: 画面.png)",
      "- /tmp/a/notes.txt",
      "- 相対/パス.txt",
      "- /tmp/a/notes.txt",
    ].join("\n"))).toEqual(["C:\\tmp\\a\\shot.png", "/tmp/a/notes.txt"]);
  });
});

describe("consultApiCostEntry", () => {
  it("トークンと概算の USD を記録し、 相談の本文は写さない", () => {
    const usage = { ...emptyUsage(), inputTokens: 1_000_000, outputTokens: 0, requests: 2, webSearchRequests: 1 };
    const entry = consultApiCostEntry({
      sessionId: "s1", vendor: "anthropic", outcome: { kind: "answer", text: "秘密の回答", usage, model: "claude-opus-5-5" },
      startedAtMs: 10_000, durationMs: 5, cwd: "/cw/engineer", requester: "hash-1", openAiPrice: null,
    });
    expect(entry).toMatchObject({ ts: 10_000, provider: "anthropic-api", model: "claude-opus-5-5", prompt: "", status: "ok", input_tokens: 1_000_000 });
    // 入力 100 万トークンの代金に、 Web 検索 1 回 (0.01 USD) を足す。
    expect(entry.cost_usd).toBeCloseTo(consultTurnCostUsd({ vendor: "anthropic", outcome: { kind: "answer", text: "", usage: { ...usage, webSearchRequests: 0 }, model: "claude-opus-5-5" }, openAiPrice: null })! + 0.01, 6);
    expect(JSON.stringify(entry)).not.toContain("秘密の回答");
    expect(JSON.parse(entry.metadata_json!)).toMatchObject({
      kind: "consult-api", session_id: "s1", requester: "hash-1", requests: 2, web_search_requests: 1, priced: true,
    });
    expect(consultRequesterHash("discord:1")).toMatch(/^[0-9a-f]{32}$/);
  });

  it("OpenAI は env の単価で概算し、 検索単価が無いのに検索したターンは計上できない", () => {
    const usage = { ...emptyUsage(), inputTokens: 1_000_000, outputTokens: 1_000_000 };
    const price = { inputPerMtok: 1, cachedInputPerMtok: 0.1, outputPerMtok: 4, webSearchPer1k: null };
    expect(consultTurnCostUsd({ vendor: "openai", outcome: { kind: "answer", text: "", usage, model: "gpt-x" }, openAiPrice: price })).toBeCloseTo(5);
    expect(consultTurnCostUsd({ vendor: "openai", outcome: { kind: "answer", text: "", usage: { ...usage, webSearchRequests: 1 }, model: "gpt-x" }, openAiPrice: price })).toBeNull();
  });

  it("単価の無いモデルは 0 USD で priced=false、 失敗は error として残す", () => {
    const entry = consultApiCostEntry({
      sessionId: "s1", vendor: "openai", outcome: { kind: "error", detail: "http_500:server", usage: emptyUsage(), model: "gpt-x" },
      startedAtMs: 10, durationMs: 5, cwd: "/cw", requester: null, openAiPrice: null,
    });
    expect(entry).toMatchObject({ provider: "openai-api", status: "error", cost_usd: 0 });
    expect(JSON.parse(entry.metadata_json!)).toMatchObject({ priced: false, error: "http_500:server" });
  });
});

describe("consult API session", () => {
  const input = {
    cwd: "/cw/engineer",
    target: { vendor: "anthropic" as const, model: "claude-opus-5-5", effort: "medium" as const },
    scope: "subsidiary" as const,
    requester: { platform: "discord" as const, id: "111111111" },
    subsidiaryId: "sub", departmentId: "dept", requesterDiscordUserId: "111111111",
    sourceDiscordGuildId: "222222222", sourceDiscordChannelId: "333333333", startupTaskText: "質問",
  };

  it("metadata に API の印と Discord の結び付けを書き、 読み戻せる", () => {
    const metadata = consultApiSessionMetadata(input);
    expect(metadata).toMatchObject({
      consult_api: { vendor: "anthropic", model: "claude-opus-5-5", effort: "medium", scope: "subsidiary", requester: { platform: "discord", id: "111111111" } },
      subsidiary_id: "sub", discord_requester_user_id: "111111111", discord_source_channel_id: "333333333", discord_startup_task: "質問",
    });
    expect(readConsultApiMetadata(JSON.stringify(metadata))).toEqual({
      vendor: "anthropic", model: "claude-opus-5-5", effort: "medium", scope: "subsidiary", requester: { platform: "discord", id: "111111111" },
    });
    // 範囲の印が無ければ狭い方 (子会社と同じ扱い)、 依頼者が無ければ null。
    expect(readConsultApiMetadata(JSON.stringify({ consult_api: { vendor: "anthropic", model: "m", effort: "medium" } })))
      .toMatchObject({ scope: "subsidiary", requester: null });
    expect(readConsultApiMetadata("{")).toBeNull();
    expect(readConsultApiMetadata(JSON.stringify({ consult_api: { vendor: "x" } }))).toBeNull();
  });

  it("consult-api の行を作り、 start を残して session.started を出す", () => {
    const inserted: unknown[] = [];
    const events: unknown[] = [];
    const emitted: unknown[] = [];
    const id = registerConsultApiSession({
      repo: { insertSession: (row: unknown) => { inserted.push(row); }, appendEvent: (event: unknown) => { events.push(event); } } as never,
      emit: (event) => emitted.push(event),
      nowSec: () => 50,
      newId: () => "consult-1",
    }, input);
    expect(id).toBe("consult-1");
    expect(inserted[0]).toMatchObject({ id: "consult-1", provider: "consult-api", repo_path: "/cw/engineer", department_id: "dept" });
    expect(events[0]).toMatchObject({ kind: "start" });
    expect(emitted[0]).toMatchObject({ type: "session.started", session_id: "consult-1", provider: "consult-api" });
  });
});

describe("consult API prompt", () => {
  it("ローカルのファイル・シェルが無いことを伝え、 役職の指示と社内資料の地図を添える", () => {
    const restriction = consultApiRestriction({ fetchLink: true, webFetch: true });
    expect(restriction).toContain("fetch_link");
    const prompt = buildConsultApiSystemPrompt({ restriction, roleGuidance: "## 役職の指示", knowledgeContext: "## 地図" });
    expect(prompt).toContain(restriction);
    expect(prompt).toContain("## 役職の指示");
    expect(prompt).toContain("## 地図");
    expect(buildConsultApiSystemPrompt({ restriction, roleGuidance: null, knowledgeContext: null })).not.toContain("## 地図");
  });
});
