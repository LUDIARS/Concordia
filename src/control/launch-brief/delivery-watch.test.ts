import { describe, expect, it } from "vitest";
import {
  LAUNCH_BRIEF_DEADLINE_SEC,
  LAUNCH_BRIEF_LOSS_GRACE_SEC,
  LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS,
  LAUNCH_BRIEF_RESEND_HEADER,
} from "./delivery-policy.js";
import { createLaunchBriefWatch, type LaunchBrief } from "./delivery-watch.js";

const BRIEF: LaunchBrief = {
  sessionId: "child",
  parentSessionId: "parent",
  source: "auto:repo-agent-brief",
  text: "【リポ担当】あなたは親セッション parent から実装を任された担当です。\n\n## 依頼文 (親が記述)\n秘密の依頼本文",
  promptFilePath: null,
  stagedFilePath: "/tmp/staged.md",
};

function harness(overrides: Partial<LaunchBrief> = {}) {
  const state = {
    now: 1_000,
    userTexts: [] as string[],
    ended: false,
    parentActive: true,
    threads: [] as string[],
    parents: [] as string[],
    resends: [] as Array<{ text: string; source: string }>,
    removed: [] as string[],
    timers: 0,
  };
  const watch = createLaunchBriefWatch({
    userTexts: () => state.userTexts,
    isEnded: () => state.ended,
    isActive: () => state.parentActive,
    readPromptFile: async (path) => (path === "/prompts/full.md" ? "委託の全文\n報告の手順" : null),
    removeFile: async (path) => { state.removed.push(path); },
    postThread: async (_id, text) => { state.threads.push(text); },
    injectParent: (_id, text) => { state.parents.push(text); },
    resend: (_id, text, source) => { state.resends.push({ text, source }); },
    now: () => state.now,
    every: () => { state.timers++; return () => { state.timers--; }; },
    warn: () => undefined,
  });
  watch.track({ ...BRIEF, ...overrides });
  const advance = async (seconds: number) => { state.now += seconds; await watch.sweep(); };
  return { watch, state, advance };
}

describe("起動時の依頼文の配送監視", () => {
  it("子の user 発言が来なければ親とスレッドへ知らせて 1 回だけ再送し、 再送後も無ければ知らせて終える", async () => {
    const h = harness();
    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC - 1);
    expect(h.state.resends).toEqual([]);

    await h.advance(1);
    expect(h.state.resends).toEqual([{ text: `${LAUNCH_BRIEF_RESEND_HEADER}${BRIEF.text}`, source: BRIEF.source }]);
    expect(h.state.threads).toHaveLength(1);
    expect(h.state.parents[0]).toContain("child");
    expect(h.state.parents[0]).toContain("届いていません");

    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect(h.state.resends).toHaveLength(1);
    expect(h.state.threads).toHaveLength(2);
    expect(h.state.parents).toHaveLength(2);
    expect(h.watch.isTracking("child")).toBe(false);
    expect(h.state.timers).toBe(0);
    // INV-1: 通知に本文を載せない。
    expect([...h.state.threads, ...h.state.parents].join("\n")).not.toContain("秘密の依頼本文");
  });

  it.each([
    ["inject した本文", `[from Cc] ${BRIEF.text.replace(/\n/g, "\r\n")}`],
    ["起動引数の指示", "次のファイルを読み、その依頼に従ってください: C:/s/initial-prompt.md"],
  ])("%s が user 発言にあれば到達として一時ファイルを消す", async (_label, frame) => {
    const h = harness();
    h.state.userTexts = [frame];
    await h.advance(5);
    expect(h.watch.isTracking("child")).toBe(false);
    expect(h.state.removed).toEqual(["/tmp/staged.md"]);
    expect([h.state.threads, h.state.parents, h.state.resends]).toEqual([[], [], []]);
  });

  it("別の user 発言だけがあるときは、 知らせるが二重実行を避けて再送しない", async () => {
    const h = harness();
    h.state.userTexts = ["[Cc Session policy] 作業ポリシー"];
    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect(h.state.resends).toEqual([]);
    expect(h.state.parents[0]).toContain("確認できません");
    expect(h.watch.isTracking("child")).toBe(false);
  });

  it.each(["lictor.inject.unsubmitted", "lictor.inject.dropped"])(
    "依頼文の %s は、 別の user 発言があっても猶予の後に再送する",
    async (kind) => {
      const h = harness();
      h.state.userTexts = ["[Cc Session policy] 作業ポリシー"];
      await h.watch.onEvent("child", kind, { source: BRIEF.source, event_type: "session.inject", reason: "hold_expired" });
      await h.advance(LAUNCH_BRIEF_LOSS_GRACE_SEC);
      expect(h.state.resends).toHaveLength(1);
      expect(h.state.parents).toHaveLength(1);
    },
  );

  it("起動時の案内など別の inject の喪失では再送しない", async () => {
    const h = harness();
    await h.watch.onEvent("child", "lictor.inject.dropped", { source: "session-work-policy", reason: "hold_expired" });
    await h.advance(LAUNCH_BRIEF_LOSS_GRACE_SEC);
    expect(h.state.resends).toEqual([]);
  });

  it("終了中の破棄は再送せずに知らせて終える", async () => {
    const h = harness();
    await h.watch.onEvent("child", "lictor.inject.dropped", { source: BRIEF.source, reason: "session_ending" });
    expect(h.state.resends).toEqual([]);
    expect(h.state.parents).toHaveLength(1);
    expect(h.watch.isTracking("child")).toBe(false);
  });

  it("引数で渡せなかったときは知らせ、 打鍵経路を待ってから未着なら再送する", async () => {
    const h = harness();
    await h.watch.onEvent("child", "lictor.initial_prompt.fallback", { reason: "stage-failed", provider: "claude" });
    expect(h.state.parents[0]).toContain("stage-failed");
    expect(h.state.removed).toEqual(["/tmp/staged.md"]);
    await h.advance(LAUNCH_BRIEF_LOSS_GRACE_SEC);
    expect(h.state.resends).toEqual([]);
    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect(h.state.resends).toHaveLength(1);
  });

  it.each(["provider-unsupported", "file-too-large"])("想定内の fallback (%s) は知らせない", async (reason) => {
    const h = harness();
    await h.watch.onEvent("child", "lictor.initial_prompt.fallback", { reason });
    expect([h.state.threads, h.state.parents]).toEqual([[], []]);
    expect(h.watch.isTracking("child")).toBe(true);
  });

  it("起動直後の保留は上限まで期限を延ばす", async () => {
    const h = harness();
    for (let i = 0; i <= LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS; i++) {
      await h.watch.onEvent("child", "lictor.inject.held_startup", { held_count: 1 });
      if (i < LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS) {
        await h.advance(LAUNCH_BRIEF_DEADLINE_SEC - 1);
        expect(h.state.resends).toEqual([]);
      }
    }
    await h.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect(h.state.resends).toHaveLength(1);
  });

  it("委託は全文ファイルを再送し、 そのファイルは消さない", async () => {
    const h = harness({ text: "第 1 段", promptFilePath: "/prompts/full.md", stagedFilePath: null, source: "auto:launch-brief" });
    await h.watch.onEvent("child", "lictor.inject.unsubmitted", { source: "delegation-prompt" });
    await h.advance(LAUNCH_BRIEF_LOSS_GRACE_SEC);
    expect(h.state.resends[0]!.text).toBe(`${LAUNCH_BRIEF_RESEND_HEADER}委託の全文\n報告の手順`);
    expect(h.state.removed).toEqual([]);
  });

  it("子が終了したら通知せず終える。 親が居なければスレッドだけに知らせる", async () => {
    const ended = harness();
    ended.state.ended = true;
    await ended.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect([ended.state.threads, ended.state.resends]).toEqual([[], []]);
    expect(ended.watch.isTracking("child")).toBe(false);

    const orphan = harness();
    orphan.state.parentActive = false;
    await orphan.advance(LAUNCH_BRIEF_DEADLINE_SEC);
    expect(orphan.state.threads).toHaveLength(1);
    expect(orphan.state.parents).toEqual([]);
    expect(orphan.state.resends).toHaveLength(1);
  });
});
