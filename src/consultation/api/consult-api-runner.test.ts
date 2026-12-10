import { describe, expect, it, vi } from "vitest";
import type { SessionRow } from "../../shared/types.js";
import {
  ConsultApiRunner,
  CONSULT_API_TEXT,
  isConsultRequesterSource,
  type ConsultApiRunnerPorts,
  type ConsultTranscriptFrame,
  type ConsultTurnBudgetPort,
  type ConsultTurnMeter,
} from "./consult-api-runner.js";
import type { TranscriptEntryView } from "./consult-api-history.js";
import { CONSULT_OPENING_NOTICE_HEAD } from "./consult-api-notice.js";
import { emptyUsage, type ConsultModelRequest, type ConsultTurnOutcome } from "./consult-api-types.js";
import { ORG_BUDGET_TEXT, type OrgBudgetRefusalReason } from "../../org-budget/budget-refusal.js";

const KEY = "test-placeholder-key-0002";
const REQUESTER = "111111111";
const FROM_REQUESTER = `discord:${REQUESTER}`;
const NOW_MS = 1_800_000_000_000;

function session(overrides: Partial<SessionRow> = {}, consult: Record<string, unknown> = {}): SessionRow {
  return {
    id: "c1", provider: "consult-api", status: "active", repo_path: "/cw/engineer", started_at: NOW_MS / 1000 - 60,
    metadata: JSON.stringify({ subsidiary_id: "sub-a", consult_api: {
      vendor: "anthropic", model: "claude-opus-5-5", effort: "medium", scope: "head-office",
      requester: { platform: "discord", id: REQUESTER }, ...consult,
    } }),
    ...overrides,
  } as SessionRow;
}

/** 予算の口の代わり (開く・止めた発言を数える・残った予約を閉じる回数を記録する)。 */
function fakeBudget(options: { refuse?: OrgBudgetRefusalReason } = {}) {
  const opened: Parameters<ConsultTurnBudgetPort["openTurn"]>[0][] = [];
  const counted: number[] = [];
  const closed: number[] = [];
  const meter: ConsultTurnMeter = {
    reserve: async () => ({ ok: true, ticket: "r", webSearchUses: 0, webFetchUses: 0 }),
    settle: async () => {},
    closeOutstanding: async () => { closed.push(1); },
    countBlockedTurn: async () => { counted.push(1); return { ok: true }; },
  };
  const port: ConsultTurnBudgetPort = {
    openTurn: async (input) => {
      opened.push(input);
      return options.refuse ? { ok: false, reason: options.refuse } : { ok: true, turn: { meter, endUserId: "e".repeat(64) } };
    },
  };
  return { port, opened, counted, closed, meter };
}

function harness(options: {
  key?: string | null;
  outcomes?: ConsultTurnOutcome[];
  row?: SessionRow;
  blocked?: boolean;
  budget?: ReturnType<typeof fakeBudget> | null;
} = {}) {
  const budget = options.budget === undefined ? fakeBudget() : options.budget;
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
    requesterBlocked: async () => options.blocked === true,
    budget: budget?.port ?? null,
    historyMaxTokens: () => 60_000,
    historyRetentionSec: 7 * 86_400,
    waitForRelayTarget: async () => {},
    promptBlocked: async () => false,
    log: { info: () => {}, warn: (message) => { warnings.push(message); } },
    nowMs: () => NOW_MS,
  };
  return {
    runner: new ConsultApiRunner(ports), ports, frames, requests, createClient, readAttachments, warnings, budget,
    setRow: (next: SessionRow) => { row = next; },
  };
}

/** 始めの通知を除いた frame。 */
const talk = (h: ReturnType<typeof harness>) => h.frames.filter((f) => !f.payload.text.startsWith(CONSULT_OPENING_NOTICE_HEAD));

const say = (h: ReturnType<typeof harness>, text: string, source = FROM_REQUESTER) =>
  h.runner.handleEvent({ type: "session.inject", target_session_id: "c1", text, source, ts: 2 } as never);

describe("ConsultApiRunner", () => {
  it("初回の指示の前に始めの通知を 1 度だけ出し、 1 ターン呼んで回答はキーを伏せて最終回答として返す", async () => {
    const h = harness({ outcomes: [{ kind: "answer", text: `答え ${KEY}`, usage: emptyUsage(), model: "claude-opus-5-5" }] });
    await h.runner.start("c1", "最初の質問");
    expect(h.frames.map((f) => f.payload.role)).toEqual(["assistant", "user", "assistant"]);
    const notice = h.frames[0]!.payload;
    expect(notice).toMatchObject({ role: "assistant", phase: "final_answer" });
    for (const phrase of ["AI", "確かめ", "Anthropic", "法律・医療・金融", "18 歳未満"]) expect(notice.text).toContain(phrase);
    expect(notice.text).not.toMatch(/USD|\$|円/);
    expect(h.frames[2]!.payload).toMatchObject({ phase: "final_answer" });
    expect(h.frames[2]!.payload.text).not.toContain(KEY);
    // 通知は履歴に入れない (先頭は相談者の発言)。
    expect(h.requests[0]!.turns).toEqual([{ role: "user", text: "最初の質問", attachments: [] }]);
    expect(h.requests[0]!.serverTools).toEqual({ webFetch: true, webFetchAllowedDomains: null });
    expect(h.requests[0]!.meter).toBe(h.budget!.meter);
    expect(h.requests[0]!.endUserId).toBe("e".repeat(64));
    expect(h.budget!.opened[0]).toEqual({
      sessionId: "c1", platform: "discord", requesterId: REQUESTER, subsidiaryId: "sub-a", vendor: "anthropic", model: "claude-opus-5-5", blocked: false,
    });
    expect(h.budget!.closed).toHaveLength(1);
    // 再起動して初回をやり直しても、 通知は重ねない。
    await h.runner.start("c1", "もう一度");
    expect(h.frames.filter((f) => f.payload.text.startsWith(CONSULT_OPENING_NOTICE_HEAD))).toHaveLength(1);
  });

  it("通知を出せなければ初回のターンは答えない", async () => {
    const h = harness();
    const post = h.ports.postFrame;
    h.ports.postFrame = async (id, seq, frame) => {
      if (frame.payload.text.startsWith(CONSULT_OPENING_NOTICE_HEAD)) throw new Error("transcript-frame 503");
      await post(id, seq, frame);
    };
    await h.runner.start("c1", "質問");
    expect(h.createClient).not.toHaveBeenCalled();
    expect(h.frames).toEqual([]);
  });

  it("キーが無ければ API を呼ばず、 定型文だけを返す (env の名前はログにだけ出す)", async () => {
    const h = harness({ key: null });
    await h.runner.start("c1", "質問");
    expect(h.createClient).not.toHaveBeenCalled();
    expect(talk(h).at(-1)!.payload.text).toBe(CONSULT_API_TEXT.unavailable);
    expect(h.warnings.join("\n")).toContain("organization key is not configured");
  });

  it("予算の口が無い・依頼者の分からないセッションは答えない (fail-closed)", async () => {
    const noBudget = harness({ budget: null });
    await noBudget.runner.start("c1", "質問");
    expect(noBudget.createClient).not.toHaveBeenCalled();
    expect(talk(noBudget).at(-1)!.payload.text).toBe(CONSULT_API_TEXT.unavailable);
    const noRequester = harness({ row: session({}, { requester: null }) });
    await noRequester.runner.start("c1", "質問");
    expect(noRequester.createClient).not.toHaveBeenCalled();
    expect(noRequester.budget!.opened).toHaveLength(0);
    expect(talk(noRequester).at(-1)!.payload.text).toBe(CONSULT_API_TEXT.unavailable);
  });

  it("依頼者本人の発言だけを受け取り、 ほかの人・Cc の自動の注入は渡さない。 履歴を持って次のターンを呼ぶ", async () => {
    const h = harness();
    await h.runner.start("c1", "質問 1");
    await say(h, "作業ポリシー", "auto:policy");
    await say(h, "横から", "discord:999999999");
    await h.runner.idle("c1");
    expect(h.requests).toHaveLength(1);
    await say(h, "質問 2");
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
    await say(h, "Q");
    await h.runner.idle("c1");
    h.setRow(session({ status: "ended" }));
    await say(h, "Q");
    await h.runner.idle("c1");
    expect(h.frames).toEqual([]);
  });

  it("相談者の発言は情報保護の判定に通し、 止めた発言は API に渡さず本文も残さない", async () => {
    const h = harness();
    h.ports.promptBlocked = async (_id, text) => text.includes("社外秘");
    await h.runner.start("c1", "質問 1");
    await say(h, "社外秘の資料です");
    await h.runner.idle("c1");
    expect(h.requests).toHaveLength(1);
    expect(JSON.stringify(h.frames)).not.toContain("社外秘の資料です");
    expect(h.frames.at(-1)!.payload.text).toBe(CONSULT_API_TEXT.blockedPrompt);
    // 止めた発言も 1 回分として数える (F5b)。
    expect(h.budget!.counted).toHaveLength(1);
  });

  it("拒否と失敗は定型文で返す (応答の本文・エラーの詳細を出さない)", async () => {
    const h = harness({ outcomes: [
      { kind: "refusal", usage: emptyUsage(), model: "m" },
      { kind: "error", detail: "http_500:api_error", usage: emptyUsage(), model: "m" },
    ] });
    await h.runner.start("c1", "Q1");
    await say(h, "Q2");
    await h.runner.idle("c1");
    const answers = talk(h).filter((f) => f.payload.role === "assistant").map((f) => f.payload.text);
    expect(answers).toEqual([CONSULT_API_TEXT.refusal, CONSULT_API_TEXT.error]);
    expect(h.warnings.join("\n")).toContain("http_500:api_error");
  });

  it("止めた依頼者には定型文だけを返し、 発言も残さない", async () => {
    const h = harness({ blocked: true, budget: fakeBudget({ refuse: "blocked_requester" }) });
    await h.runner.start("c1", "Q1");
    expect(h.createClient).not.toHaveBeenCalled();
    expect(h.budget!.opened[0]).toMatchObject({ blocked: true });
    expect(talk(h).map((f) => f.payload.text)).toEqual([ORG_BUDGET_TEXT.blocked]);
  });

  it("予算で断られたら API を呼ばず、 金額を出さない決まった文だけを返す", async () => {
    const refused = harness({ budget: fakeBudget({ refuse: "person_day" }) });
    await refused.runner.start("c1", "Q");
    expect(refused.createClient).not.toHaveBeenCalled();
    expect(talk(refused).at(-1)!.payload.text).toBe(ORG_BUDGET_TEXT.personDay);
    const midway = harness({ outcomes: [{ kind: "budget", reason: "company_tier", usage: emptyUsage(), model: "m" }] });
    await midway.runner.start("c1", "Q");
    expect(talk(midway).at(-1)!.payload.text).toBe(ORG_BUDGET_TEXT.busy);
    expect(midway.budget!.closed).toHaveLength(1);
  });

  it("ターンの途中で例外が出ても、 残った予約を閉じる", async () => {
    const h = harness();
    h.ports.systemPrompt = async () => { throw new Error("guidance broken"); };
    await h.runner.start("c1", "Q");
    expect(h.budget!.closed).toHaveLength(1);
    expect(h.warnings.join("\n")).toContain("guidance broken");
  });

  it("添付は最新の相談者の発言のものだけを読む", async () => {
    const h = harness();
    await h.runner.start("c1", "Q1");
    await say(h, "Q2");
    await h.runner.idle("c1");
    expect(h.readAttachments.mock.calls.map((call) => (call as unknown[])[1])).toEqual(["Q1", "Q2"]);
  });

  it("保存期間を過ぎたセッションでは、 古いやりとりが消えたことを一度だけ添える", async () => {
    const h = harness({ row: session({ started_at: NOW_MS / 1000 - 8 * 86_400 }) });
    await h.runner.start("c1", "Q1");
    await say(h, "Q2");
    await h.runner.idle("c1");
    const answers = talk(h).filter((f) => f.payload.role === "assistant").map((f) => f.payload.text);
    expect(answers[0]!.startsWith(CONSULT_API_TEXT.historyExpired)).toBe(true);
    expect(answers[1]).toBe("答え");
  });

  it("結び付けを待つ間に届いた発言は初回のターンの後に回す", async () => {
    let release!: () => void;
    const gate = new Promise<void>((resolve) => { release = resolve; });
    const h = harness();
    h.ports.waitForRelayTarget = () => gate;
    const started = h.runner.start("c1", "最初");
    await say(h, "次");
    release();
    await started;
    await h.runner.idle("c1");
    expect(h.frames.filter((f) => f.payload.role === "user").map((f) => f.payload.text)).toEqual(["最初", "次"]);
  });
});
