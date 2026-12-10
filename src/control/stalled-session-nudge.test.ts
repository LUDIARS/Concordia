import { describe, it, expect, beforeEach, afterEach } from "vitest";
import { eventBus } from "../events.js";
import { isActivityStalled } from "./session-activity.js";
import type { SessionRow } from "../shared/types.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import {
  isAwaitingHumanInput,
  isUnansweredNudge,
  shouldNudge,
  buildNudgeText,
  startStalledSessionNudge,
  STALL_NUDGE_SOURCE,
  STALL_NUDGE_SENTINEL,
} from "./stalled-session-nudge.js";

function fakeSession(over: Partial<SessionRow> = {}): SessionRow {
  return {
    id: "sess-1",
    provider: "claude-code",
    repo_path: "/r",
    repo_origin: null,
    branch: null,
    host: "h",
    started_at: 0,
    ended_at: null,
    status: "active",
    last_seen_at: 0,
    current_task: null,
    transcript_path: null,
    metadata: null,
    ws_clients: 0,
    ...over,
  } as SessionRow;
}

/** active session のみ返す最小 repo stub。 */
function fakeRepo(active: SessionRow[]): SessionsRepo {
  return {
    findAllActive: () => active,
    findSession: (id: string) => active.find((row) => row.id === id) ?? null,
    updateMetadata:(id:string,update:(current:Record<string,unknown>)=>Record<string,unknown>) => {
      const row=active.find((item)=>item.id===id);if(row) row.metadata=JSON.stringify(update(JSON.parse(row.metadata ?? "{}")));
    },
    mergeMetadata: (id: string, patch: Record<string, unknown>) => {
      const row = active.find((item) => item.id === id);
      if (row) row.metadata = JSON.stringify({ ...JSON.parse(row.metadata ?? "{}"), ...patch });
    },
  } as unknown as SessionsRepo;
}

const jsonl = (...objs: unknown[]) => objs.map((o) => JSON.stringify(o)).join("\n");

describe("isAwaitingHumanInput", () => {
  it("末尾の assistant が ask マーカー → awaiting=true", async () => {
    const tail = jsonl(
      { role: "user", content: "やって" },
      { role: "assistant", content: "どちらにしますか？\n```ask\n{\"question\":\"A or B\"}\n```" },
    );
    expect(isAwaitingHumanInput(tail)).toBe(true);
  });

  it("ask の後に user 回答が来ている → awaiting=false (回答済み)", async () => {
    const tail = jsonl(
      { role: "assistant", content: "```ask\n{\"question\":\"A or B\"}\n```" },
      { role: "user", content: "A で" },
    );
    expect(isAwaitingHumanInput(tail)).toBe(false);
  });

  it("普通の assistant 出力 (ask 無し) → awaiting=false", async () => {
    const tail = jsonl(
      { role: "user", content: "やって" },
      { role: "assistant", content: "実装しました。次に進みます。" },
    );
    expect(isAwaitingHumanInput(tail)).toBe(false);
  });

  it("content 配列形式の ask マーカーも拾う", async () => {
    const tail = jsonl({
      role: "assistant",
      content: [{ type: "text", text: "確認です\n```ask\n{}\n```" }],
    });
    expect(isAwaitingHumanInput(tail)).toBe(true);
  });

  it("JSONL でない生テキストでも末尾に ask フェンスがあれば true", async () => {
    expect(isAwaitingHumanInput("質問です\n```ask\n{}\n```")).toBe(true);
  });

  it("空 / null は false", async () => {
    expect(isAwaitingHumanInput(null)).toBe(false);
    expect(isAwaitingHumanInput("")).toBe(false);
  });
});

describe("shouldNudge", () => {
  const base = {
    idleMs: 3_600_000,
    idleThresholdMs: 3_600_000,
    awaiting: false,
    lastNudgeMs: null,
    cooldownMs: 3_600_000,
    nowMs: 10_000_000,
  };
  it("idle 閾値到達 + 非 awaiting + cooldown 無し → true", async () => {
    expect(shouldNudge(base)).toBe(true);
  });
  it("idle 閾値未満 → false", async () => {
    expect(shouldNudge({ ...base, idleMs: 3_599_000 })).toBe(false);
  });
  it("awaiting → false", async () => {
    expect(shouldNudge({ ...base, awaiting: true })).toBe(false);
  });
  it("cooldown 内 → false", async () => {
    expect(shouldNudge({ ...base, lastNudgeMs: base.nowMs - 100 })).toBe(false);
  });
  it("cooldown 経過 → true", async () => {
    expect(shouldNudge({ ...base, lastNudgeMs: base.nowMs - 3_600_001 })).toBe(true);
  });
  it("cooldown 経過でも前回 nudge 以降 会話が動いていない (無反応) → false", async () => {
    const lastNudgeMs = base.nowMs - 3_600_001;
    expect(
      shouldNudge({ ...base, lastNudgeMs, lastActivityMs: lastNudgeMs - 1 }),
    ).toBe(false);
  });
  it("前回 nudge の後に会話が動いた (反応あり) → true", async () => {
    const lastNudgeMs = base.nowMs - 7_200_000;
    expect(
      shouldNudge({ ...base, lastNudgeMs, lastActivityMs: lastNudgeMs + 60_000 }),
    ).toBe(true);
  });
  it("nudge 履歴が無ければ lastActivityMs は判定に使わない", async () => {
    expect(shouldNudge({ ...base, lastNudgeMs: null, lastActivityMs: 0 })).toBe(true);
  });
});

describe("isUnansweredNudge", () => {
  it("末尾が sentinel 付き user (= 未応答の自動確認) → true", async () => {
    const tail = jsonl(
      { role: "assistant", content: "実装中です。" },
      { role: "user", content: buildNudgeText("claude-code") },
    );
    expect(isUnansweredNudge(tail)).toBe(true);
  });

  it("nudge の後に assistant が応答している → false (反応あり)", async () => {
    const tail = jsonl(
      { role: "user", content: `${STALL_NUDGE_SENTINEL} しばらく応答が止まっているようです。` },
      { role: "assistant", content: "人間の確認待ちで待機していました。" },
    );
    expect(isUnansweredNudge(tail)).toBe(false);
  });

  it("sentinel を含まない user (人間の実入力) → false", async () => {
    const tail = jsonl({ role: "user", content: "続きをやって" });
    expect(isUnansweredNudge(tail)).toBe(false);
  });

  it("tool_result が末尾 (セッション稼働中) → false", async () => {
    const tail = jsonl(
      { role: "user", content: `${STALL_NUDGE_SENTINEL} 確認` },
      { type: "tool_result", content: "ok" },
    );
    expect(isUnansweredNudge(tail)).toBe(false);
  });

  it("content 配列形式の nudge も拾う", async () => {
    const tail = jsonl({
      role: "user",
      content: [{ type: "text", text: `${STALL_NUDGE_SENTINEL} しばらく応答が止まっているようです。` }],
    });
    expect(isUnansweredNudge(tail)).toBe(true);
  });

  it("Codex rollout の payload 内にある nudge も拾う", async () => {
    const tail = jsonl({
      type: "response_item",
      payload: {
        type: "message",
        role: "user",
        content: [{ type: "input_text", text: buildNudgeText("codex-cli") }],
      },
    });
    expect(isUnansweredNudge(tail)).toBe(true);
  });

  it("Codex rollout の nudge 後に assistant / tool が動いていれば false", async () => {
    const nudge = {
      type: "response_item",
      payload: {
        type: "message",
        role: "user",
        content: [{ type: "input_text", text: buildNudgeText("codex-cli") }],
      },
    };
    expect(isUnansweredNudge(jsonl(
      nudge,
      {
        type: "response_item",
        payload: {
          type: "message",
          role: "assistant",
          content: [{ type: "output_text", text: "状況を確認します。" }],
        },
      },
    ))).toBe(false);
    expect(isUnansweredNudge(jsonl(
      nudge,
      { type: "response_item", payload: { type: "function_call", name: "shell_command" } },
    ))).toBe(false);
  });

  it("人間の入力中に sentinel が引用されただけなら false", async () => {
    const tail = jsonl({ role: "user", content: `ログに ${STALL_NUDGE_SENTINEL} と出ています` });
    expect(isUnansweredNudge(tail)).toBe(false);
  });

  it("空 / null / 非 JSONL は false", async () => {
    expect(isUnansweredNudge(null)).toBe(false);
    expect(isUnansweredNudge("")).toBe(false);
    expect(isUnansweredNudge("生テキストのみ")).toBe(false);
    expect(isUnansweredNudge(jsonl(null, [], 42))).toBe(false);
  });
});

describe("buildNudgeText", () => {
  it("外部状態が取れなければ unknown として再照合を促す", async () => {
    const t = buildNudgeText("claude-code");
    expect(t).toContain("state=unknown");
    expect(t).toContain("Actio・審査・委託状態は取得できていません");
    expect(t).toContain("保存済みのタスク参照から再照合してください");
  });

  it("終了・実行許可と誤読させず、人間の確認待ちを維持する", async () => {
    const t = buildNudgeText("claude-code");
    expect(t).toContain("終了指示でも新たな実行許可でもありません");
    expect(t).not.toMatch(/残作業が無ければ.*session-end/);
    expect(t).toContain("未許可のsession-end");
    expect(t).toContain("人間の確認待ちは維持");
  });
});

describe("startStalledSessionNudge.runOnce", () => {
  let received: Array<Record<string, unknown>> = [];
  let unsub: (() => void) | null = null;
  const NOW = 100_000_000;

  beforeEach(() => {
    received = [];
    unsub = eventBus.subscribe((ev) => received.push(ev as Record<string, unknown>));
  });
  afterEach(() => {
    unsub?.();
    unsub = null;
  });

  function injects() {
    return received.filter((e) => e.type === "session.inject");
  }

  it("1 時間以上 idle で非 awaiting の session を nudge する", async () => {
    const s = fakeSession({ id: "idle-1" });
    const h = startStalledSessionNudge({
      repo: fakeRepo([s]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 3_700_000, // ~61 分前
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      intervalMs: 1_000_000,
    });
    const nudged = await h.runOnce();
    h.stop();
    expect(nudged).toEqual(["idle-1"]);
    const ev = injects()[0];
    expect(ev.target_session_id).toBe("idle-1");
    expect(ev.source).toBe(STALL_NUDGE_SOURCE);
  });

  it("does not nudge a session whose department turned auto-check off (consultation, departments.md §9.6)", async () => {
    const s = fakeSession({ id: "consult-1" });
    const h = startStalledSessionNudge({
      repo: fakeRepo([s]), now: () => NOW,
      transcriptMtimeMs: async () => NOW - 3_700_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "回答しました。" }),
      intervalMs: 1_000_000,
      isAutoCheckDisabled: (session) => session.id === "consult-1",
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects()).toHaveLength(0);
  });

  it("does not nudge a session with an explicit human wait", async () => {
    const s = fakeSession({ id: "human-wait", metadata: JSON.stringify({ cc_human_wait: {
      active: true, summary: "判断待ち", task_references: ["actio:T-1"], since: NOW,
    } }) });
    const h = startStalledSessionNudge({
      repo: fakeRepo([s]), now: () => NOW,
      transcriptMtimeMs: async () => NOW - 3_700_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "待機します。" }),
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects()).toHaveLength(0);
  });

  it("nudge と同時に session.stall_nudged (本文・個人識別子なし) を emit する", async () => {
    const s = fakeSession({ id: "idle-2" });
    const h = startStalledSessionNudge({
      repo: fakeRepo([s]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 3_700_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      intervalMs: 1_000_000,
    });
    await h.runOnce();
    h.stop();
    const notices = received.filter((e) => e.type === "session.stall_nudged");
    expect(notices.length).toBe(1);
    expect(notices[0].target_session_id).toBe("idle-2");
    expect(typeof notices[0].idle_sec).toBe("number");
    // 通知イベントは nudge 本文を持たない (Discord へ全文を出さない契約)。
    expect("text" in notices[0]).toBe(false);
    expect("mention_user_id" in notices[0]).toBe(false);
  });

  // 自動確認に返答するだけで他に動きが無いセッション。git・PR・現況は quietGit などで差し替える。
  function activityHarness(id: string, over: Partial<Parameters<typeof startStalledSessionNudge>[0]> = {}) {
    const s = fakeSession({ id });
    const repo = fakeRepo([s]);
    const state = { clock: NOW, activity: NOW - 3_700_000, tail: jsonl({ role: "user", content: "[自動確認] 前回" }, { role: "assistant", content: "[変化なし]" }) };
    const h = startStalledSessionNudge({
      repo,
      now: () => state.clock,
      transcriptMtimeMs: async () => state.activity,
      readTranscriptTail: async () => state.tail,
      resolveWorkState: async () => ({ workflow: "revisor", tasks: [], delegations: [], prs: [{ status: "open", checkStatus: "running" }] }),
      observeGit: async () => ({ head: "aaa", worktree: "" }),
      sideReportedAt: async () => 100,
      idleSec: 600,
      cooldownSec: 600,
      intervalMs: 1_000_000,
      ...over,
    });
    /** 1 周回し、セッションは自動確認へ返答だけする (末尾は自動確認とその返答)。 */
    const step = async (reply: unknown[] = [{ role: "assistant", content: "[変化なし]" }]) => {
      await h.runOnce();
      const nudge = injects().at(-1);
      state.activity = state.clock + 60_000;
      state.tail = jsonl({ role: "user", content: String(nudge?.text ?? "") }, ...reply);
      state.clock += 3_600_000;
    };
    const progress = () => JSON.parse(s.metadata ?? "{}").cc_followup_progress;
    return { h, state, step, progress };
  }

  it("動きが無ければ unknown でも変化なしとして数え、止まっている扱いになる (確認は送り Discord へは報告しない)", async () => {
    const { h, step, progress } = activityHarness("quiet-1", {
      resolveWorkState: async () => ({ workflow: "unknown", tasks: [], delegations: [], prs: [], unavailable: ["actio"] }),
    });
    try {
      await step(); // 初回: 変化あり
      await step(); // 返答だけ: 変化なし 1
      await step(); // 返答だけ: 変化なし 2
    } finally {
      h.stop();
    }
    const texts = injects().map((e) => String(e.text));
    expect(texts).toHaveLength(3);
    expect(texts[0]).not.toContain("観測できる動き");
    expect(texts[1]).toContain("観測できる動き");
    expect(texts[2]).toContain("`[変化なし]`");
    expect(progress().unchanged_count).toBe(2);
    expect(progress().state).toBe("unknown");
    expect(isActivityStalled(progress().unchanged_count)).toBe(true);
    expect(received.filter((e) => e.type === "session.stall_nudged")).toHaveLength(1);
  });

  it("コミット・人間の入力・PR の状態変化・現況報告があれば変化ありとして数え直す", async () => {
    let head = "aaa";
    let checkStatus = "running";
    let side = 100;
    const { h, step, progress } = activityHarness("moving-1", {
      observeGit: async () => ({ head, worktree: "" }),
      resolveWorkState: async () => ({ workflow: "revisor", tasks: [], delegations: [], prs: [{ status: "open", checkStatus }] }),
      sideReportedAt: async () => side,
    });
    try {
      await step(); // 初回
      await step(); // 変化なし
      expect(progress().unchanged_count).toBe(1);
      head = "bbb";
      await step(); // コミット
      expect(progress().unchanged_count).toBe(0);
      await step([{ role: "user", content: "PR の指摘を直して" }, { role: "assistant", content: "直します" }]);
      await step(); // 人間の入力が前回の確認後にある
      expect(progress().unchanged_count).toBe(0);
      checkStatus = "failed";
      await step(); // 審査失敗へ変化
      expect(progress().unchanged_count).toBe(0);
      side = 200;
      await step(); // サイドチャンネル現況の更新
      expect(progress().unchanged_count).toBe(0);
    } finally {
      h.stop();
    }
    const texts = injects().map((e) => String(e.text));
    expect(texts[1]).toContain("観測できる動き");
    expect(texts[2]).not.toContain("観測できる動き");
    expect(texts[5]).toContain("state=review-failed");
  });

  it("自動確認への返答で道具を使っただけ (tool_result) は動きに数えない", async () => {
    const { h, step, progress } = activityHarness("readonly-1");
    try {
      await step([
        { type: "user", message: { role: "user", content: [{ type: "tool_result", content: "git status: clean" }] } },
        { role: "assistant", content: "[変化なし]" },
      ]);
      await step();
    } finally {
      h.stop();
    }
    expect(progress().unchanged_count).toBe(1);
  });

  it("goal metadata があっても未記録の設計を確認し、再実装を決めつけない", async () => {
    const s = fakeSession({ id: "watch-1", metadata: JSON.stringify({ goal: { mode: "watch" } }) });
    const h = startStalledSessionNudge({
      repo: fakeRepo([s]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 3_700_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual(["watch-1"]);
    h.stop();
    const ev = injects()[0];
    expect(ev.text).toContain("state=unknown");
    expect(ev.text).toContain("Actio・審査・委託状態は取得できていません");
    expect(ev.text).toContain("審査・委託状態は取得できていません");
    expect(ev.text).toContain("人間の確認待ちは維持");
    expect(ev.text).not.toContain("再実装してください");
  });

  it("idle が閾値未満なら nudge しない", async () => {
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "fresh" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 300_000, // 5 分前 (既定 idle 閾値 600 秒未満)
      readTranscriptTail: async () => "",
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects().length).toBe(0);
  });

  it("ask で人間判断待ちの session は除外する", async () => {
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "waiting" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 7_200_000, // 2h idle
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "```ask\n{}\n```" }),
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects().length).toBe(0);
  });

  it("未回答の Cc 質問カードがある session は除外する (ask マーカーが無くても)", async () => {
    let tailReads = 0;
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "card-waiting" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 7_200_000, // 2h idle
      readTranscriptTail: async () => {
        tailReads++;
        return jsonl({ role: "assistant", content: "どうしますか。" });
      },
      hasPendingQuestion: async () => true,
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects().length).toBe(0);
    // 質問カード判定は transcript 読みより前に効く (無駄な tail 読みをしない)。
    expect(tailReads).toBe(0);
  });

  it("質問カードが回答済みなら通常どおり nudge する", async () => {
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "card-answered" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 7_200_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      hasPendingQuestion: async () => false,
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual(["card-answered"]);
    h.stop();
  });

  it("質問カードの照会に失敗した session は安全側で除外し、走査を続ける", async () => {
    const sessions = [fakeSession({ id: "lookup-failed" }), fakeSession({ id: "next-session" })];
    const h = startStalledSessionNudge({
      repo: fakeRepo(sessions),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 7_200_000,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      hasPendingQuestion: async (sessionId) => {
        if (sessionId === "lookup-failed") throw new Error("question lookup failed");
        return false;
      },
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual(["next-session"]);
    h.stop();
  });

  it("transcript 不明 (mtime null) は計測不能としてスキップ", async () => {
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "no-transcript" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => null,
      readTranscriptTail: async () => null,
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
  });

  it("cooldown 内は再 nudge せず、無反応のままなら cooldown 後も再確認しない", async () => {
    let clock = NOW;
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "idle-1" })]),
      now: () => clock,
      transcriptMtimeMs: async () => 0, // 常に大きく idle、 nudge 後も一切動かない
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
      idleSec: 3600,
      cooldownSec: 3600,
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual(["idle-1"]);
    clock += 60_000; // 1 分後
    expect(await h.runOnce()).toEqual([]); // cooldown 内
    clock += 3_600_001; // cooldown 経過。 だが transcript 無更新 = 前回確認に反応が無い
    expect(await h.runOnce()).toEqual([]);
    h.stop();
  });

  it("AIの応答後に再停滞した作業を人間待ちへ変換せず再確認する", async () => {
    let clock = NOW;
    let mtime = 0; // 初回は大きく idle
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "idle-1" })]),
      now: () => clock,
      transcriptMtimeMs: async () => mtime,
      readTranscriptTail: async () => jsonl({ role: "assistant", content: "状況を整理しました。" }),
      idleSec: 3600,
      cooldownSec: 3600,
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual(["idle-1"]);
    mtime = clock + 60_000; // nudge の 1 分後にセッションが応答した (反応あり)
    clock += 7_200_000; // その後また 2 時間止まった (cooldown も経過)
    expect(await h.runOnce()).toEqual(["idle-1"]);
    h.stop();
  });

  it("transcript 末尾が未応答の自動確認なら nudge しない (Cc 再起動で履歴が消えても)", async () => {
    // lastNudge の in-memory 記録が無い状態 (= Cc 再起動後) を新規 handle で再現。
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "renudge-after-restart" })]),
      now: () => NOW,
      transcriptMtimeMs: async () => NOW - 7_200_000, // 2h idle
      readTranscriptTail: async () =>
        jsonl(
          { role: "assistant", content: "実装中です。" },
          { role: "user", content: buildNudgeText("claude-code") },
        ),
      intervalMs: 1_000_000,
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects().length).toBe(0);
  });

  describe.each(["claude-code", "codex-cli"] as const)("Lictor の最終 frame 時刻で判定する (%s)", (provider) => {
    it("ファイル mtime が新しくても Lictor の時刻が古ければ停止とみなす", async () => {
      const h = startStalledSessionNudge({
        repo: fakeRepo([fakeSession({ id: `lictor-stale-${provider}`, provider })]),
        now: () => NOW,
        lastActivityMs: () => NOW - 7_200_000,
        transcriptMtimeMs: async () => NOW, // provider 固有の書き込みで mtime だけ動いている
        readTranscriptTail: async () => jsonl({ role: "assistant", content: "続けます。" }),
        intervalMs: 1_000_000,
      });
      expect(await h.runOnce()).toEqual([`lictor-stale-${provider}`]);
      h.stop();
    });

    it("ファイル mtime が古くても Lictor の時刻が新しければ停止とみなさない", async () => {
      const h = startStalledSessionNudge({
        repo: fakeRepo([fakeSession({ id: `lictor-fresh-${provider}`, provider })]),
        now: () => NOW,
        lastActivityMs: async () => NOW - 60_000,
        transcriptMtimeMs: async () => 0,
        readTranscriptTail: async () => jsonl({ role: "assistant", content: "続けます。" }),
        intervalMs: 1_000_000,
      });
      expect(await h.runOnce()).toEqual([]);
      h.stop();
    });

    it("前回確認後に Lictor の時刻が動かなければ再確認せず、動けば再確認する", async () => {
      let clock = NOW;
      let activity = 0;
      const h = startStalledSessionNudge({
        repo: fakeRepo([fakeSession({ id: `lictor-cycle-${provider}`, provider })]),
        now: () => clock,
        lastActivityMs: () => activity,
        transcriptMtimeMs: async () => clock, // mtime は判定に使われない
        readTranscriptTail: async () => jsonl({ role: "assistant", content: "状況を整理しました。" }),
        idleSec: 3600,
        cooldownSec: 3600,
        intervalMs: 1_000_000,
      });
      expect(await h.runOnce()).toEqual([`lictor-cycle-${provider}`]);
      clock += 7_200_000; // cooldown 経過。 Lictor からの frame は届いていない = 無反応
      expect(await h.runOnce()).toEqual([]);
      activity = clock + 60_000; // セッションが応答した frame が届いた
      clock += 7_200_000;
      expect(await h.runOnce()).toEqual([`lictor-cycle-${provider}`]);
      h.stop();
    });

    it("Lictor の frame が 1 件も無いときだけ mtime へ後方互換で落ちる", async () => {
      const h = startStalledSessionNudge({
        repo: fakeRepo([fakeSession({ id: `legacy-${provider}`, provider })]),
        now: () => NOW,
        lastActivityMs: () => null,
        transcriptMtimeMs: async () => NOW - 7_200_000,
        readTranscriptTail: async () => jsonl({ role: "assistant", content: "完了。" }),
        intervalMs: 1_000_000,
      });
      expect(await h.runOnce()).toEqual([`legacy-${provider}`]);
      h.stop();
    });
  });

  it("enabled=false なら何もしない", async () => {
    const h = startStalledSessionNudge({
      repo: fakeRepo([fakeSession({ id: "idle-1" })]),
      enabled: false,
      now: () => NOW,
      transcriptMtimeMs: async () => 0,
      readTranscriptTail: async () => "",
    });
    expect(await h.runOnce()).toEqual([]);
    h.stop();
    expect(injects().length).toBe(0);
  });
});
