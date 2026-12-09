import { describe, expect, it } from "vitest";
import {
  CONSULT_INTAKE_UNVERIFIED,
  CONSULT_REQUESTER_BLOCKED,
  CONSULT_REQUESTER_UNVERIFIED,
  consultAcceptance,
  rosterEntryCurated,
} from "./consult-api-requester.js";
import { CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS, estimateTokens, trimConsultHistory } from "./consult-api-limits.js";
import {
  consultHistoryMaxTokensFromEnv,
  consultOpenAiEnabledFromEnv,
  consultWebFetchAllowedDomainsFromEnv,
  RETIRED_CONSULT_ENV,
  retiredConsultEnvSet,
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
import { consultApiSessionMetadata, readConsultApiMetadata, readConsultSubsidiaryId, registerConsultApiSession } from "./consult-api-session.js";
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

  it("名簿は人が手を入れた行だけ数える (発言で自動に載った行は数えない)", () => {
    expect(rosterEntryCurated(roster())).toBe(false);
    expect(rosterEntryCurated(roster({ note: "外部講師" }))).toBe(true);
    expect(rosterEntryCurated(roster({ role: "executive" }))).toBe(true);
    expect(rosterEntryCurated(roster({ updated_at: 200 }))).toBe(true);
    expect(rosterEntryCurated(null)).toBe(false);
  });

});

describe("consult API limits", () => {
  it("回数・費用の env の上限は読まない (組織キー予算へ移した)。 設定されていれば名前だけを返す", () => {
    expect(RETIRED_CONSULT_ENV).toContain("CONCORDIA_CONSULT_BLOCKED_REQUESTERS");
    expect(RETIRED_CONSULT_ENV).toContain("CONCORDIA_CONSULT_DAILY_USD_LIMIT");
    expect(retiredConsultEnvSet({ CONCORDIA_CONSULT_DAILY_TURN_LIMIT: "3", CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK: " ", OTHER: "x" }))
      .toEqual(["CONCORDIA_CONSULT_DAILY_TURN_LIMIT"]);
    expect(consultHistoryMaxTokensFromEnv({})).toBe(CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS);
    expect(consultHistoryMaxTokensFromEnv({ CONCORDIA_CONSULT_HISTORY_MAX_TOKENS: "500" })).toBe(500);
    expect(consultHistoryMaxTokensFromEnv({ CONCORDIA_CONSULT_HISTORY_MAX_TOKENS: "-1" })).toBe(CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS);
  });

  it("履歴は推定トークン数の上限まで古い方から落とし、 先頭を相談者の発言にそろえる", () => {
    const t = (role: "user" | "assistant", text: string) => ({ role, text, attachments: [] });
    const turns = [t("user", "あ".repeat(50)), t("assistant", "い".repeat(50)), t("user", "う".repeat(50)), t("assistant", "え".repeat(50)), t("user", "最新")];
    const trimmed = trimConsultHistory(turns, 120);
    expect(trimmed.turns.map((x) => x.text)).toEqual(["う".repeat(50), "え".repeat(50), "最新"]);
    expect(trimmed.dropped).toBe(2);
    expect(trimConsultHistory([t("user", "x".repeat(10_000))], 10).turns).toHaveLength(1);
    expect(estimateTokens("abcd日本")).toBe(3);
  });

  it("OpenAI は既定で閉じ、 Web 取得のドメインは env で決める", () => {
    expect(consultOpenAiEnabledFromEnv({})).toBe(false);
    expect(consultOpenAiEnabledFromEnv({ CONCORDIA_CONSULT_OPENAI_ENABLED: "true" })).toBe(true);
    expect(consultWebFetchAllowedDomainsFromEnv({})).toBeNull();
    expect(consultWebFetchAllowedDomainsFromEnv({ CONCORDIA_CONSULT_WEB_FETCH_ALLOWED_DOMAINS: "Example.com, bad domain, docs.example.org" }))
      .toEqual(["example.com", "docs.example.org"]);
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
    expect(readConsultSubsidiaryId(JSON.stringify(metadata))).toBe("sub");
    expect(readConsultSubsidiaryId(JSON.stringify({}))).toBeNull();
  });

  it("予算の人と会社の印 (生の ID ではない) を consult_api.org_budget に書く", () => {
    const metadata = consultApiSessionMetadata({ ...input, orgBudget: { person_id: "p-1", company_id: "sub" } });
    expect(metadata.consult_api).toMatchObject({ org_budget: { person_id: "p-1", company_id: "sub" } });
    expect(consultApiSessionMetadata(input).consult_api).not.toHaveProperty("org_budget");
  });

  it("consult-api の行を作り、 start を残して session.started を出す", async () => {
    const inserted: unknown[] = [];
    const events: unknown[] = [];
    const emitted: unknown[] = [];
    const id = registerConsultApiSession({
      repo: { insertSession: (row: unknown) => { inserted.push(row); }, appendEvent: (event: unknown) => { events.push(event); } } as never,
      emit: (event) => emitted.push(event),
      nowSec: () => 50,
      newId: () => "consult-1",
    }, input);
    expect(await id).toBe("consult-1");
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
    // 技術相談に限り、 法律・医療・金融の個別の助言はしない (spec org-key-budget §8.2)。
    expect(restriction).toContain("法律・医療・金融");
  });
});
