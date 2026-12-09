import Database from "better-sqlite3";
import { afterEach, describe, expect, it, vi } from "vitest";
import { ChatRepo } from "../db/chat-repo.js";
import { PatrolLearningRepo } from "../db/patrol-learning-repo.js";
import { RuleConversationsRepo } from "../db/rule-conversations-repo.js";
import { RuleVersionsRepo } from "../db/rule-versions-repo.js";
import { RulesRepo, type RuleRow } from "../db/rules-repo.js";
import { applyMigrations } from "../db/schema.js";
import { runLearningPass, type LearningLoopDeps } from "./patrol-learning-loop.js";
import { PATROL_LEARNING_JOURNAL_SOURCE, createLearningJournalSync } from "./patrol-learning-journal.js";
import type { ReviewResult } from "./review.js";
import { testDbPort } from "../../tests/helpers/db.js";

const open: Database.Database[] = [];
afterEach(() => { for (const db of open.splice(0)) db.close(); });

const CHANNEL = "1546109590930853962";
/** 実行日の翌日のローカル時刻 (秒)。 chat 行の ts は実時刻なので、 2 日の窓に収まる日にする。 */
const TOMORROW = new Date(Date.now() + 86400_000);
const at = (h: number, m = 0) =>
  Math.floor(new Date(TOMORROW.getFullYear(), TOMORROW.getMonth(), TOMORROW.getDate(), h, m).getTime() / 1000);

const EXTRACT = JSON.stringify({ genres: ["game"], sentiment: "positive", request: "もっとゲームの話", tone: null });
const PROPOSAL = JSON.stringify({
  summary: "ゲームに寄せる", prefer_genres: ["game"], prefer_ratio: 0.8, learned_instructions: "新作ゲームは具体名を挙げる",
});

async function setup(opts: { runner?: LearningLoopDeps["runner"]; validate?: (rule: RuleRow) => ReviewResult; learning?: boolean } = {}) {
  const db = new Database(":memory:");
  open.push(db);
  applyMigrations(db);
  const rules = new RulesRepo(testDbPort(db));
  const chat = new ChatRepo(testDbPort(db));
  const conversations = new RuleConversationsRepo(testDbPort(db));
  const versions = new RuleVersionsRepo(testDbPort(db));
  const repo = new PatrolLearningRepo(testDbPort(db));
  const rule = await rules.insert({
    id: "glab", description: "d", trigger_type: "tick", tick_sec: 1800, event_kind: null, conditions: "[]",
    instructions: "短く", target: "chitchat", cooldown_sec: 1800, added_by: "human", enabled: true,
    config_version: 2, execution_mode: "patrol",
    action_config: JSON.stringify({
      kind: "material-chat", source_ids: ["tendentia-public-trends"], scope_key: "public", discord_channel_id: CHANNEL,
      ...(opts.learning === false ? { learning: { enabled: false } } : {}),
    }),
  });
  const clock = { sec: at(3) };
  const runner = vi.fn(opts.runner ?? (async (prompt: string) => ({
    ok: true, stderr: "", stdout: prompt.includes("取り出す係") ? EXTRACT : PROPOSAL,
  })));
  let seq = 0;
  const deps: LearningLoopDeps = {
    repo, rules, versions, reactions: { reactorsByMessage: async () => ({ distinct: 2, fine: 2, bad: 0 }) },
    runner,
    validate: async (r) => opts.validate?.(r) ?? { ok: true },
    inherit: async () => null,
    ruleForChannel: async (id) => (id === CHANNEL ? await rules.find("glab") : null),
    nowMs: () => clock.sec * 1000,
    newId: () => `run-${++seq}`,
  };
  /** 巡回の投稿 + 人間の返信 1 件 + 返信でない会話 1 件。 */
  const conversation = async (n: number) => {
    const root = await chat.insert({ channel: "chitchat", session_id: null, author_label: "噂坂 聞 (巡回)", text: "話題", in_reply_to: null, is_actionable: false, metadata: JSON.stringify({ source: "patrol", patrol_discord_channel_id: CHANNEL }) });
    await conversations.open({ conversation_id: `c${n}`, rule_id: "glab", rule_revision: 1, root_chat_id: root.id, channel: "chitchat", scope_key: "public", source_ref: null, expires_at: clock.sec + 60, now: clock.sec });
    const reply = await chat.insert({ channel: "chitchat", session_id: null, author_label: "部員", text: `秘密の本文 ${n}`, in_reply_to: root.id, is_actionable: false, metadata: JSON.stringify({ source: "discord", discord_user_id: "u1", patrol_discord_channel_id: CHANNEL }) });
    await conversations.recordInbound(reply.id, `c${n}`, clock.sec);
    chat.insert({ channel: "chitchat", session_id: null, author_label: "部員", text: `雑談 ${n}`, in_reply_to: null, is_actionable: false, metadata: JSON.stringify({ source: "discord", discord_user_id: "u2", patrol_discord_channel_id: CHANNEL }) });
  };
  return { db, rules, versions, repo, conversations, deps, clock, runner, conversation, rule };
}

describe("patrol learning fragments", () => {
  it("makes fragments from replies and non-reply channel talk without keeping the text", async () => {
    const h = await setup();
    await h.conversation(1);
    const r = await runLearningPass(h.deps);
    expect(r.messageFragments).toBe(2);
    const fragments = await h.repo.recentFragments("glab");
    expect(fragments).toHaveLength(2);
    expect(fragments.every((f) => f.status === "ok" && !String(f.signal).includes("本文") && !String(f.signal).includes("雑談"))).toBe(true);
    expect(JSON.parse(fragments[0].signal!)).toMatchObject({ genres: ["game"], request: "もっとゲームの話" });
    // 同じ発言は 2 度抽出しない
    await runLearningPass(h.deps);
    expect(h.runner).toHaveBeenCalledTimes(2);
  });

  it("adds a deterministic fragment when a conversation closes", async () => {
    const h = await setup();
    await h.conversation(1);
    await h.conversations.closeExpired(h.clock.sec + 120);
    const r = await runLearningPass(h.deps);
    expect(r.conversationFragments).toBe(1);
    const conv = (await h.repo.recentFragments("glab")).find((f) => f.kind === "conversation")!;
    expect(JSON.parse(conv.signal!)).toEqual({ replies: 0, followups: 0, reactors: 2, fine: 2, bad: 0, title: null });
  });

  it("skips extraction for rules with learning turned off", async () => {
    const h = await setup({ learning: false });
    await h.conversation(1);
    await runLearningPass(h.deps);
    expect(h.runner).not.toHaveBeenCalled();
    expect((await h.repo.recentFragments("glab")).every((f) => f.status === "failed")).toBe(true);
  });
});

describe("daily learning (auto-applied)", () => {
  async function withFragments(h: Awaited<ReturnType<typeof setup>>) {
    await h.conversation(1);
    await h.conversation(2);
    await runLearningPass(h.deps);
    await runLearningPass(h.deps);
  }

  it("adds related knowledge to the learning material and keeps only its sources in the result", async () => {
    const extract = JSON.stringify({ genres: ["game"], keywords: ["例のゲーム"], sentiment: "positive", request: null, tone: null });
    const h = await setup({ runner: async (prompt) => ({ ok: true, stderr: "", stdout: prompt.includes("取り出す係") ? extract : PROPOSAL }) });
    const base = { id: 1, seq: 0, url: null, repo: null, path: null, source_updated_at: null, fetched_at: 1 };
    const publicChunk = { ...base, source_kind: "ludiars" as const, doc_type: "readme" as const, doc_key: "repo:Ex:README.md", title: "Examplia README", scope: "public" as const, body: "公開の資料の本文" };
    const hqChunk = { ...base, source_kind: "notion" as const, doc_type: "notion-page" as const, doc_key: "notion:p1", title: "例の授業資料", scope: "hq" as const, body: "本社だけの本文" };
    const select = vi.fn(async () => [publicChunk, hqChunk]);
    h.deps.knowledge = { select };
    await withFragments(h);
    expect(select).not.toHaveBeenCalled();
    h.clock.sec = at(4, 5);
    expect((await runLearningPass(h.deps)).learned).toMatchObject({ status: "applied" });
    // 公開の宛先の rule なので hq は引かない (返されても使わない)
    expect(select).toHaveBeenCalledWith(expect.objectContaining({ allowHq: false, texts: expect.arrayContaining(["例のゲーム"]) }));
    const learnPrompt = h.runner.mock.calls.map((c) => c[0] as string).find((p) => p.includes("少しだけ調整する係"))!;
    expect(learnPrompt).toContain("related_knowledge");
    expect(learnPrompt).toContain("次に寄せる関連話題");
    expect(learnPrompt).toContain("公開の資料の本文");
    expect(learnPrompt).not.toContain("本社だけの本文");
    // 学習結果には出典 (doc_key / 題) だけ。 本文は残さない
    const [run] = await h.repo.listRuns("glab");
    expect(JSON.parse(run!.proposal!).related_knowledge).toEqual([{ doc_key: "repo:Ex:README.md", title: "Examplia README" }]);
    expect(JSON.stringify(run)).not.toContain("公開の資料の本文");
  });

  it("waits until 04:00, then applies once per day as a new version by learning", async () => {
    const h = await setup();
    await withFragments(h);
    expect((await runLearningPass(h.deps)).learned).toBeNull(); // 03:00
    h.clock.sec = at(4, 5);
    const r = await runLearningPass(h.deps);
    expect(r.learned).toMatchObject({ ruleId: "glab", status: "applied" });
    const rule = (await h.rules.find("glab"))!;
    expect(rule.revision).toBe(2);
    const config = JSON.parse(rule.action_config!);
    expect(config.filters).toMatchObject({ prefer_genres: ["game"], prefer_ratio: 0.8 });
    expect(config.learned.instructions).toBe("新作ゲームは具体名を挙げる");
    expect(config.discord_channel_id).toBe(CHANNEL);
    expect((await h.versions.list("glab")).map((v) => v.actor)).toContain("learning");
    expect(await h.repo.unconsumed("glab")).toHaveLength(0);
    const again = await runLearningPass(h.deps);
    expect(again.learned).toBeNull();
    expect(await h.repo.listRuns("glab")).toHaveLength(1);
  });

  it("puts the day's learning into the Memoria diary once, and resends after a failure", async () => {
    const h = await setup();
    await withFragments(h);
    const put = vi.fn(async () => ({ ok: false as const, kind: "unknown" as const, error: "down" }));
    h.deps.journal = createLearningJournalSync({ repo: h.repo, journal: { putDiarySection: put } });
    h.clock.sec = at(4, 5);
    await runLearningPass(h.deps);
    expect(put).toHaveBeenCalledTimes(1);
    const [day, source, body] = put.mock.calls[0] as unknown as [string, string, { title: string; markdown: string }];
    expect(source).toBe(PATROL_LEARNING_JOURNAL_SOURCE);
    expect(body.title).toBe(`巡回チャットの学習 (${day})`);
    expect(body.markdown).toContain("### glab — 反映した");
    expect(body.markdown).toContain("優先するジャンル: game");
    // 学習に使った会話 (返信と返信先の投稿) も載る。 発言者の名前は載らない
    expect(body.markdown).toContain("発言 「秘密の本文 1」 ← 返信先 「話題」");
    expect(body.markdown).toContain("発言 「雑談 2」");
    expect(body.markdown).not.toContain("部員");
    expect(await h.repo.sourcesForRun((await h.repo.listRuns("glab"))[0].run_id)).toHaveLength(4);
    // 届かなかったので次の pass でもう一度送る。 届いたら同じ内容は送らない
    put.mockResolvedValue({ ok: true, value: {} } as never);
    await runLearningPass(h.deps);
    await runLearningPass(h.deps);
    expect(put).toHaveBeenCalledTimes(2);
  });

  it("skips the day with too few fragments", async () => {
    const h = await setup();
    await h.conversation(1);
    await runLearningPass(h.deps);
    h.clock.sec = at(5);
    const r = await runLearningPass(h.deps);
    expect(r.learned).toMatchObject({ status: "skipped" });
    expect((await h.rules.find("glab"))!.revision).toBe(1);
  });

  it("rejects proposals that fail validation and keeps the rule", async () => {
    const h = await setup({ validate: () => ({ ok: false, reason: "bad" }) });
    await withFragments(h);
    h.clock.sec = at(5);
    expect((await runLearningPass(h.deps)).learned).toMatchObject({ status: "rejected", reason: "bad" });
    expect((await h.rules.find("glab"))!.revision).toBe(1);
  });

  it("rejects an unreadable proposal", async () => {
    const h = await setup({
      runner: async (prompt) => ({ ok: true, stderr: "", stdout: prompt.includes("取り出す係") ? EXTRACT : "変えません" }),
    });
    await withFragments(h);
    h.clock.sec = at(5);
    expect((await runLearningPass(h.deps)).learned).toMatchObject({ status: "rejected", reason: "unparsable proposal" });
  });
});
