import { describe, expect, it, vi } from "vitest";
import type { SessionRow } from "../../shared/types.js";
import {
  ConsultApiRunner,
  CONSULT_API_TEXT,
  isConsultRequesterSource,
  type ConsultApiRunnerPorts,
  type ConsultTranscriptFrame,
} from "./consult-api-runner.js";
import type { TranscriptEntryView } from "./consult-api-history.js";
import { CONSULT_API_DEFAULT_LIMITS, type ConsultUsageWindow } from "./consult-api-limits.js";
import { emptyUsage, type ConsultModelRequest, type ConsultTurnOutcome } from "./consult-api-types.js";

const KEY = "test-placeholder-key-0002";
const REQUESTER = "111111111";
const FROM_REQUESTER = `discord:${REQUESTER}`;
const NOW_MS = 1_800_000_000_000;

function session(overrides: Partial<SessionRow> = {}, consult: Record<string, unknown> = {}): SessionRow {
  return {
    id: "c1", provider: "consult-api", status: "active", repo_path: "/cw/engineer", started_at: NOW_MS / 1000 - 60,
    metadata: JSON.stringify({ consult_api: {
      vendor: "anthropic", model: "claude-opus-5-5", effort: "medium", scope: "head-office",
      requester: { platform: "discord", id: REQUESTER }, ...consult,
    } }),
    ...overrides,
  } as SessionRow;
}

function harness(options: {
  key?: string | null;
  outcomes?: ConsultTurnOutcome[];
  row?: SessionRow;
  blocked?: boolean;
  usage?: (input: { requester?: string; sessionId?: string }) => ConsultUsageWindow;
} = {}) {
  const frames: (ConsultTranscriptFrame & { seq: number })[] = [];
  const requests: ConsultModelRequest[] = [];
  const outcomes = [...(options.outcomes ?? [])];
  let row = options.row ?? session();
  const createClient = vi.fn(() => ({
    vendor: "anthropic" as const,
    model: "claude-opus-5-5",
    runTurn: async (request: ConsultModelRequest) => {
      requests.push(request);
      return outcomes.shift() ?? { kind: "answer" as const, text: "答え", usage: emptyUsage(), model: "claude-opus-5-5" };
    },
  }));
  const recordCost = vi.fn();
  const readAttachments = vi.fn(async () => []);
  const warnings: string[] = [];
  const ports: ConsultApiRunnerPorts = {
    findSession: () => row,
    transcript: () => frames.map((f): TranscriptEntryView => ({ kind: f.kind, payload: f.payload })),
    nextSeq: () => frames.length,
    postFrame: async (_id, seq, frame) => { frames.push({ ...frame, seq }); },
    apiKey: () => (options.key === undefined ? KEY : options.key),
    createClient,
    tools: async () => [],
    serverTools: (meta) => ({ webFetch: meta.scope === "head-office", webFetchAllowedDomains: null }),
    systemPrompt: async () => "sys",
    readAttachments,
    attachmentBudgetBytes: 1000,
    recordCost,
    requesterBlocked: () => options.blocked === true,
    limits: () => CONSULT_API_DEFAULT_LIMITS,
    usageSince: (input) => options.usage?.(input) ?? { turns: 0, usd: 0, unpriced: 0 },
    openAiPrice: () => null,
    historyRetentionSec: 7 * 86_400,
    waitForRelayTarget: async () => {},
    promptBlocked: async () => false,
    log: { info: () => {}, warn: (message) => { warnings.push(message); } },
    nowMs: () => NOW_MS,
  };
  return {
    runner: new ConsultApiRunner(ports), ports, frames, requests, createClient, recordCost, readAttachments, warnings,
    setRow: (next: SessionRow) => { row = next; },
  };
}

const say = (h: ReturnType<typeof harness>, text: string, source = FROM_REQUESTER) =>
  h.runner.handleEvent({ type: "session.inject", target_session_id: "c1", text, source, ts: 2 } as never);

describe("ConsultApiRunner", () => {
  it("初回の指示で 1 ターン呼び、 回答はキーを伏せて最終回答として返し、 依頼者のハッシュ付きで費用を記録する", async () => {
    const h = harness({ outcomes: [{ kind: "answer", text: `答え ${KEY}`, usage: emptyUsage(), model: "claude-opus-5-5" }] });
    await h.runner.start("c1", "最初の質問");
    expect(h.frames.map((f) => f.payload.role)).toEqual(["user", "assistant"]);
    expect(h.frames[1]!.payload).toMatchObject({ phase: "final_answer" });
    expect(h.frames[1]!.payload.text).not.toContain(KEY);
    expect(h.requests[0]!.turns).toEqual([{ role: "user", text: "最初の質問", attachments: [] }]);
    expect(h.requests[0]!.serverTools).toEqual({ webFetch: true, webFetchAllowedDomains: null });
    const cost = h.recordCost.mock.calls[0]![0] as { provider: string; prompt: string; ts: number; metadata_json: string };
    expect(cost).toMatchObject({ provider: "anthropic-api", prompt: "", ts: NOW_MS });
    expect(JSON.parse(cost.metadata_json).requester).toMatch(/^[0-9a-f]{32}$/);
    expect(cost.metadata_json).not.toContain(REQUESTER);
  });

  it("キーが無ければ API を呼ばず、 定型文だけを返す (env の名前はログにだけ出す)", async () => {
    const h = harness({ key: null });
    await h.runner.start("c1", "質問");
    expect(h.createClient).not.toHaveBeenCalled();
    expect(h.frames[1]!.payload.text).toBe(CONSULT_API_TEXT.unavailable);
    expect(h.warnings.join("\n")).toContain("organization key is not configured");
  });

  it("依頼者本人の発言だけを受け取り、 ほかの人・Cc の自動の注入は渡さない。 履歴を持って次のターンを呼ぶ", async () => {
    const h = harness();
    await h.runner.start("c1", "質問 1");
    say(h, "作業ポリシー", "auto:policy");
    say(h, "横から", "discord:999999999");
    await h.runner.idle("c1");
    expect(h.requests).toHaveLength(1);
    say(h, "質問 2");
    await h.runner.idle("c1");
    expect(h.requests).toHaveLength(2);
    expect(h.requests[1]!.turns.map((t) => [t.role, t.text])).toEqual([["user", "質問 1"], ["assistant", "答え"], ["user", "質問 2"]]);
  });

  it("依頼者の印の無いセッションは誰の発言も受け取らない", () => {
    expect(isConsultRequesterSource(FROM_REQUESTER, null)).toBe(false);
    expect(isConsultRequesterSource(FROM_REQUESTER, {
      vendor: "anthropic", model: "m", effort: "medium", scope: "head-office", requester: null,
    })).toBe(false);
    expect(isConsultRequesterSource(`slack:${REQUESTER}`, {
      vendor: "anthropic", model: "m", effort: "medium", scope: "head-office", requester: { platform: "discord", id: REQUESTER },
    })).toBe(false);
  });

  it("相談ではない・終わったセッションへの発言は受け取らない", async () => {
    const h = harness({ row: session({ provider: "claude-code" }) });
    say(h, "Q");
    await h.runner.idle("c1");
    h.setRow(session({ status: "ended" }));
    say(h, "Q");
    await h.runner.idle("c1");
    expect(h.frames).toEqual([]);
  });

  it("相談者の発言は情報保護の判定に通し、 止めた発言は API に渡さず本文も残さない", async () => {
    const h = harness();
    h.ports.promptBlocked = async (_id, text) => text.includes("社外秘");
    await h.runner.start("c1", "質問 1");
    say(h, "社外秘の資料です");
    await h.runner.idle("c1");
    expect(h.requests).toHaveLength(1);
    expect(JSON.stringify(h.frames)).not.toContain("社外秘の資料です");
    expect(h.frames.at(-1)!.payload.text).toBe(CONSULT_API_TEXT.blockedPrompt);
  });

  it("拒否と失敗は定型文で返す (応答の本文・エラーの詳細を出さない)", async () => {
    const h = harness({ outcomes: [
      { kind: "refusal", usage: emptyUsage(), model: "m" },
      { kind: "error", detail: "http_500:api_error", usage: emptyUsage(), model: "m" },
    ] });
    await h.runner.start("c1", "Q1");
    say(h, "Q2");
    await h.runner.idle("c1");
    const answers = h.frames.filter((f) => f.payload.role === "assistant").map((f) => f.payload.text);
    expect(answers).toEqual([CONSULT_API_TEXT.refusal, CONSULT_API_TEXT.error]);
    expect(h.warnings.join("\n")).toContain("http_500:api_error");
  });

  it("止めた依頼者には定型文だけを返し、 発言も残さない", async () => {
    const h = harness({ blocked: true });
    await h.runner.start("c1", "Q1");
    expect(h.createClient).not.toHaveBeenCalled();
    expect(h.frames.map((f) => f.payload.text)).toEqual([CONSULT_API_TEXT.blockedRequester]);
  });

  it("1 日・セッションの上限に達したら API を呼ばない。 費用を計上できないターンがあれば呼ばない", async () => {
    const daily = harness({ usage: (input) => ({ turns: input.requester ? CONSULT_API_DEFAULT_LIMITS.dailyTurns : 0, usd: 0, unpriced: 0 }) });
    await daily.runner.start("c1", "Q");
    expect(daily.createClient).not.toHaveBeenCalled();
    expect(daily.frames.at(-1)!.payload.text).toBe(CONSULT_API_TEXT.dailyLimit);
    const perSession = harness({ usage: (input) => ({ turns: 0, usd: input.sessionId ? CONSULT_API_DEFAULT_LIMITS.sessionUsd : 0, unpriced: 0 }) });
    await perSession.runner.start("c1", "Q");
    expect(perSession.frames.at(-1)!.payload.text).toBe(CONSULT_API_TEXT.sessionLimit);
    const uncountable = harness({ usage: () => ({ turns: 1, usd: 0, unpriced: 1 }) });
    await uncountable.runner.start("c1", "Q");
    expect(uncountable.frames.at(-1)!.payload.text).toBe(CONSULT_API_TEXT.uncountable);
  });

  it("添付は最新の相談者の発言のものだけを読む", async () => {
    const h = harness();
    await h.runner.start("c1", "Q1");
    say(h, "Q2");
    await h.runner.idle("c1");
    expect(h.readAttachments.mock.calls.map((call) => (call as unknown[])[1])).toEqual(["Q1", "Q2"]);
  });

  it("保存期間を過ぎたセッションでは、 古いやりとりが消えたことを一度だけ添える", async () => {
    const h = harness({ row: session({ started_at: NOW_MS / 1000 - 8 * 86_400 }) });
    await h.runner.start("c1", "Q1");
    say(h, "Q2");
    await h.runner.idle("c1");
    const answers = h.frames.filter((f) => f.payload.role === "assistant").map((f) => f.payload.text);
    expect(answers[0]!.startsWith(CONSULT_API_TEXT.historyExpired)).toBe(true);
    expect(answers[1]).toBe("答え");
  });

  it("結び付けを待つ間に届いた発言は初回のターンの後に回す", async () => {
    let release!: () => void;
    const gate = new Promise<void>((resolve) => { release = resolve; });
    const h = harness();
    h.ports.waitForRelayTarget = () => gate;
    const started = h.runner.start("c1", "最初");
    say(h, "次");
    release();
    await started;
    await h.runner.idle("c1");
    expect(h.frames.filter((f) => f.payload.role === "user").map((f) => f.payload.text)).toEqual(["最初", "次"]);
  });
});
