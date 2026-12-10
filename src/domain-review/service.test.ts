import { mkdir, readFile, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, makeTestDir, testDbPort } from "../../tests/helpers/db.js";
import { DomainReviewRepo } from "../db/domain-review-repo.js";
import { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { AnatomiaDomainClient } from "./anatomia-client.js";
import { PLAN_DIR_REL } from "./plan-file.js";
import { DomainReviewService, type DomainReviewPostPort } from "./service.js";

const BUSINESS_VIEW = {
  domains: [{
    id: "session-lifecycle",
    name: "session-lifecycle",
    purpose: "セッションの生死",
    status: "implemented",
    uxCritical: false,
    parentId: null,
    childIds: [],
  }],
  relations: [],
  unlinkedProgramDomains: [],
};

const PROGRAM_VIEW = {
  layers: [{ layer: "application", domains: [{ id: "session-lifecycle", cohesion: 0.7, misfitCount: 0 }] }],
  dependencies: [],
  diagnostics: [],
};

/** Anatomia の応答を丸ごと差し替える stub (isolate:false で vi.mock が効かないため DI)。 */
function stubAnatomia(overrides: Partial<Record<string, unknown>> = {}): AnatomiaDomainClient {
  return {
    resolveProjectId: vi.fn(async () => ({ ok: true, data: "concordia" })),
    listProjects: vi.fn(async () => ({ ok: true, data: [] })),
    fetchBusinessDomainView: vi.fn(async () => ({ ok: true, data: BUSINESS_VIEW })),
    fetchProgramDomainView: vi.fn(async () => ({ ok: true, data: PROGRAM_VIEW })),
    fetchRawDomains: vi.fn(async () => ({
      ok: true,
      data: [{ domain: "governance", implementorCount: 3, conforms: true, violationCount: 0 }],
    })),
    ...overrides,
  } as unknown as AnatomiaDomainClient;
}

async function makeService(input: {
  anatomia?: AnatomiaDomainClient;
  post?: DomainReviewPostPort["post"];
  domainReview?: boolean;
  repoPath?: string;
  resolveSession?: (sessionId: string) => { repoPath: string; repoOrigin: string | null } | null;
  replyAllowed?: boolean;
} = {}) {
  const db = makeTestDb();
  const projectCodes = new ProjectCodesRepo(testDbPort(db));
  const posts = new DomainReviewRepo(testDbPort(db));
  const repoPath = input.repoPath ?? "E:/Document/Ars/Concordia";
  await projectCodes.register({
    code: "Cc",
    project: "Concordia",
    repoPath,
    repoOrigin: "https://github.com/LUDIARS/Concordia.git",
    addedBy: "test",
  });
  if (input.domainReview === false) await projectCodes.update("Cc", { domainReview: false });

  const post = input.post
    ?? vi.fn(async () => ({ platform: "discord", channelId: "chan-1", messageId: "msg-1" }));
  const service = new DomainReviewService({
    projectCodes,
    posts,
    poster: { post },
    log: { info: () => undefined, warn: () => undefined },
    anatomia: input.anatomia ?? stubAnatomia(),
    // 画像は任意。 テストでは撮らない (headless Edge に依存させない)。
    captureImage: async () => null,
    isReplyAuthorAllowed: () => input.replyAllowed !== false,
    ...(input.resolveSession ? { resolveSession: input.resolveSession } : {}),
  });
  return { service, projectCodes, posts, post, repoPath };
}

describe("DomainReviewService.request", () => {
  it("対象プロジェクトなら投稿し、message id を台帳に残す", async () => {
    const { service, posts } = await makeService();
    const outcome = await service.request({ trigger: "manual", code: "Cc" });
    expect(outcome.posted).toBe(true);
    if (!outcome.posted) return;
    expect(outcome.report.source).toBe("prepared");
    expect((await posts.findPostByMessage("discord", "msg-1"))?.code).toBe("Cc");
  });

  it("投稿したレポートの出所と件数を台帳に残す (一覧が本文の代わりに返す)", async () => {
    const { service, posts } = await makeService();
    const outcome = await service.request({ trigger: "manual", code: "Cc" });
    expect(outcome.posted).toBe(true);
    expect(await posts.findPostByMessage("discord", "msg-1")).toMatchObject({
      report_source: "prepared",
      core_domain_count: 1,
      layer_count: 1,
      layer_violation_count: 0,
    });
  });

  it("domain_review が OFF なら投稿しない", async () => {
    const { service, post } = await makeService({ domainReview: false });
    const outcome = await service.request({ trigger: "manual", code: "Cc" });
    expect(outcome).toEqual({ posted: false, reason: "domain_review_disabled" });
    expect(post).not.toHaveBeenCalled();
  });

  it("未登録の略称なら投稿しない", async () => {
    const { service } = await makeService();
    expect(await service.request({ trigger: "manual", code: "Zz" }))
      .toEqual({ posted: false, reason: "project_not_registered" });
  });

  it("Anatomia が落ちていれば黙って諦める", async () => {
    const { service, post } = await makeService({
      anatomia: stubAnatomia({
        fetchBusinessDomainView: vi.fn(async () => ({ ok: false, reason: "unreachable" })),
        fetchProgramDomainView: vi.fn(async () => ({ ok: false, reason: "unreachable" })),
      }),
    });
    expect(await service.request({ trigger: "local-pr", repoOrigin: "LUDIARS/Concordia" }))
      .toEqual({ posted: false, reason: "anatomia_unreachable" });
    expect(post).not.toHaveBeenCalled();
  });

  it("prepared view の片方だけ失敗したら欠落を投稿本文で明示する", async () => {
    const missingBusiness = await makeService({
      anatomia: stubAnatomia({
        fetchBusinessDomainView: vi.fn(async () => ({ ok: false, reason: "unreachable" })),
      }),
    });
    const businessOutcome = await missingBusiness.service.request({ trigger: "manual", code: "Cc" });
    expect(businessOutcome.posted).toBe(true);
    if (!businessOutcome.posted) return;
    expect(businessOutcome.report.notes.join("\n")).toContain("business-domain-view");
    expect(businessOutcome.report.notes.join("\n")).toContain("不完全");

    const missingProgram = await makeService({
      anatomia: stubAnatomia({
        fetchProgramDomainView: vi.fn(async () => ({ ok: false, reason: "not-prepared" })),
      }),
    });
    const programOutcome = await missingProgram.service.request({ trigger: "manual", code: "Cc" });
    expect(programOutcome.posted).toBe(true);
    if (!programOutcome.posted) return;
    expect(programOutcome.report.notes.join("\n")).toContain("program-domain-view");
    expect(programOutcome.report.notes.join("\n")).toContain("不完全");
  });

  it("プロジェクト一覧の取得失敗も unknown ではなく unreachable として返す", async () => {
    const { service, post } = await makeService({
      anatomia: stubAnatomia({
        resolveProjectId: vi.fn(async () => ({ ok: false, reason: "unreachable" })),
      }),
    });
    expect(await service.request({ trigger: "manual", code: "Cc" }))
      .toEqual({ posted: false, reason: "anatomia_unreachable" });
    expect(post).not.toHaveBeenCalled();
  });

  it("Anatomia に登録が無ければ投稿しない", async () => {
    const { service } = await makeService({
      anatomia: stubAnatomia({ resolveProjectId: vi.fn(async () => ({ ok: true, data: null })) }),
    });
    expect(await service.request({ trigger: "manual", code: "Cc" }))
      .toEqual({ posted: false, reason: "anatomia_project_unknown" });
  });

  it("sibling worktree でも登録済み本体から Anatomia project を解決する", async () => {
    const resolveProjectId = vi.fn(async (path: string) => ({
      ok: true as const,
      data: path === "E:/Document/Ars/Concordia" ? "concordia" : "ars",
    }));
    const { service } = await makeService({ anatomia: stubAnatomia({ resolveProjectId }) });
    const outcome = await service.request({
      trigger: "local-pr",
      repoOrigin: "LUDIARS/Concordia",
      repoPath: "E:/Document/Ars/Concordia-feat-x",
    });
    expect(outcome.posted).toBe(true);
    if (!outcome.posted) return;
    expect(outcome.report.anatomiaProjectId).toBe("concordia");
    expect(resolveProjectId).toHaveBeenCalledTimes(1);
    expect(resolveProjectId).toHaveBeenCalledWith("E:/Document/Ars/Concordia");
  });

  it("HTTP 発火の session checkout は登録 origin が一致するときだけ plan I/O に使う", async () => {
    const registeredPath = makeTestDir("cc-domain-review-registered-");
    const sessionPath = makeTestDir("cc-domain-review-session-");
    await mkdir(join(sessionPath, PLAN_DIR_REL), { recursive: true });
    await writeFile(
      join(sessionPath, PLAN_DIR_REL, "0123456789abcdef.json"),
      JSON.stringify({ questions: ["session plan"], unresolved: [] }),
      "utf8",
    );
    const matching = await makeService({
      repoPath: registeredPath,
      resolveSession: () => ({
        repoPath: sessionPath,
        repoOrigin: "https://github.com/LUDIARS/Concordia.git",
      }),
    });
    const outcome = await matching.service.request({ trigger: "plan", code: "Cc", sessionId: "session-1" });
    expect(outcome.posted && outcome.report.planQuestions).toEqual(["session plan"]);

    const mismatched = await makeService({
      repoPath: registeredPath,
      resolveSession: () => ({ repoPath: sessionPath, repoOrigin: "other/Project" }),
    });
    const rejected = await mismatched.service.request({ trigger: "plan", code: "Cc", sessionId: "session-2" });
    expect(rejected.posted && rejected.report.planQuestions).toEqual([]);
  });

  it("未 prepare は自動契機では投稿せず、明示要求だけ生データで代替する", async () => {
    const notPrepared = () => stubAnatomia({
      fetchBusinessDomainView: vi.fn(async () => ({ ok: false, reason: "not-prepared" })),
      fetchProgramDomainView: vi.fn(async () => ({ ok: false, reason: "not-prepared" })),
    });

    const auto = await makeService({ anatomia: notPrepared() });
    expect(await auto.service.request({ trigger: "local-pr", repoOrigin: "LUDIARS/Concordia" }))
      .toEqual({ posted: false, reason: "not_prepared" });
    expect(auto.post).not.toHaveBeenCalled();

    const manual = await makeService({ anatomia: notPrepared() });
    const outcome = await manual.service.request({ trigger: "manual", code: "Cc" });
    expect(outcome.posted).toBe(true);
    if (!outcome.posted) return;
    expect(outcome.report.source).toBe("raw");
    expect(outcome.report.notes.join("")).toContain("prepare");
  });

  it("投稿に失敗したら台帳へ残さない", async () => {
    const { service, posts } = await makeService({ post: vi.fn(async () => null) });
    expect(await service.request({ trigger: "manual", code: "Cc" }))
      .toEqual({ posted: false, reason: "post_failed" });
    expect(await posts.findPostByMessage("discord", "msg-1")).toBeNull();
  });

  it("plan 契機だけ plan の問いを載せる", async () => {
    const repoPath = makeTestDir("cc-domain-review-plan-");
    await mkdir(join(repoPath, PLAN_DIR_REL), { recursive: true });
    await writeFile(
      join(repoPath, PLAN_DIR_REL, "0123456789abcdef.json"),
      JSON.stringify({ questions: ["新規ドメインの説明は妥当か"], unresolved: [] }),
      "utf8",
    );

    const withPlan = await makeService({ repoPath });
    const planned = await withPlan.service.request({ trigger: "plan", code: "Cc" });
    expect(planned.posted).toBe(true);
    if (!planned.posted) return;
    expect(planned.report.planQuestions).toEqual(["新規ドメインの説明は妥当か"]);
    expect((await withPlan.posts.findPostByMessage("discord", "msg-1"))?.plan_task_hash)
      .toBe("0123456789abcdef");

    const manual = await makeService({ repoPath });
    const unplanned = await manual.service.request({ trigger: "manual", code: "Cc" });
    expect(unplanned.posted).toBe(true);
    if (!unplanned.posted) return;
    expect(unplanned.report.planQuestions).toEqual([]);
  });
});

describe("DomainReviewService.recordReply", () => {
  let repoPath: string;

  beforeEach(async () => {
    repoPath = makeTestDir("cc-domain-review-reply-");
    await mkdir(join(repoPath, PLAN_DIR_REL), { recursive: true });
    await writeFile(
      join(repoPath, PLAN_DIR_REL, "0123456789abcdef.json"),
      JSON.stringify({ questions: ["問い"], unresolved: [] }),
      "utf8",
    );
  });

  it("知らない message への返信は取り込まない", async () => {
    const { service } = await makeService();
    expect(await service.recordReply({
      platform: "discord",
      messageId: "unknown",
      authorId: "42",
      text: "何か",
      source: "discord:c/m",
    })).toEqual({ handled: false });
  });

  it("管理職権限の無い回答者は台帳にも plan にも書き込まない", async () => {
    const { service, posts } = await makeService({ repoPath, replyAllowed: false });
    await service.request({ trigger: "plan", code: "Cc" });

    expect(await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "staff-user",
      text: "書き換えたい",
      source: "discord:c/denied",
    })).toEqual({ handled: true, authorized: false, code: "Cc" });

    const post = (await posts.findPostByMessage("discord", "msg-1"))!;
    expect(await posts.listAnswers(post.id)).toEqual([]);
    const plan = JSON.parse(
      await readFile(join(repoPath, PLAN_DIR_REL, "0123456789abcdef.json"), "utf8"),
    ) as { reviewAnswers?: unknown[] };
    expect(plan.reviewAnswers).toBeUndefined();
  });

  it("plan 起点の投稿への返信は plan の突合資料へ追記される", async () => {
    const { service, posts } = await makeService({ repoPath });
    await service.request({ trigger: "plan", code: "Cc" });

    const result = await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "説明はこう直したい",
      source: "discord:c/m",
    });
    expect(result).toMatchObject({ handled: true, kind: "plan-question", planAppended: true });

    const post = (await posts.findPostByMessage("discord", "msg-1"))!;
    const answers = await posts.listAnswers(post.id);
    expect(answers).toHaveLength(1);
    expect(answers[0]!.answer_text).toBe("説明はこう直したい");
  });

  it("plan を伴わない投稿への返信は台帳に残り、ドメインが決まらなければ選択待ちになる", async () => {
    const { service, posts } = await makeService({ repoPath });
    await service.request({ trigger: "manual", code: "Cc" });

    const result = await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "境界がおかしい",
      source: "discord:c/m",
    });
    expect(result).toMatchObject({
      handled: true,
      kind: "domain-note",
      planAppended: false,
      noteDelivery: { status: "awaiting_choice" },
    });
    const post = (await posts.findPostByMessage("discord", "msg-1"))!;
    const answers = await posts.listAnswers(post.id);
    expect(answers).toHaveLength(1);
    expect((await posts.findNoteDelivery(answers[0]!.id))?.status).toBe("awaiting_choice");
  });

  it("先頭指定のある domain-note は Anatomia の review-notes へ送り、選択でも送れる", async () => {
    const submitReviewNotes = vi.fn(async () => ({
      ok: true,
      data: { proposals: [{ proposalId: "p-1", affectedDomainIds: ["governance"] }], rejected: [] },
    }));
    const { service, posts } = await makeService({ repoPath, anatomia: stubAnatomia({ submitReviewNotes }) });
    await service.request({ trigger: "manual", code: "Cc" });

    const direct = await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "Governance：承認は二段階",
      source: "discord:c/direct",
    });
    expect(direct).toMatchObject({ noteDelivery: { status: "sent", domainId: "governance", proposalId: "p-1" } });

    const pending = await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "全体の命名が揺れている",
      source: "discord:c/pending",
    });
    const answerId = pending.handled && pending.authorized ? pending.noteDelivery?.answerId : undefined;
    expect(answerId).toBeDefined();
    expect(await service.chooseNoteDomain({ answerId: answerId!, choice: "*", platform: "discord", actorId: "42" }))
      .toMatchObject({ ok: true, outcome: { status: "sent", domainId: null } });
    expect(submitReviewNotes).toHaveBeenCalledTimes(2);
    expect((await posts.findNoteDelivery(answerId!))?.project_wide).toBe(1);
  });

  it("plan 起点の返信は review-notes へ送らない (既存挙動を変えない)", async () => {
    const submitReviewNotes = vi.fn();
    const { service } = await makeService({ repoPath, anatomia: stubAnatomia({ submitReviewNotes }) });
    await service.request({ trigger: "plan", code: "Cc" });

    const result = await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "governance: plan への回答",
      source: "discord:c/plan",
    });
    expect(result).toMatchObject({ kind: "plan-question", noteDelivery: null });
    expect(submitReviewNotes).not.toHaveBeenCalled();
  });

  it("空白だけの返信は回答として扱わない", async () => {
    const { service } = await makeService({ repoPath });
    await service.request({ trigger: "manual", code: "Cc" });
    expect(await service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "   ",
      source: "discord:c/m",
    })).toEqual({ handled: false });
  });

  it("同じ Discord 返信の再配送は plan と台帳へ一度だけ記録する", async () => {
    const { service, posts } = await makeService({ repoPath });
    await service.request({ trigger: "plan", code: "Cc" });
    const reply = {
      platform: "discord",
      messageId: "msg-1",
      authorId: "42",
      text: "同じ回答",
      source: "discord:c/reply-1",
    };

    await Promise.all([service.recordReply(reply), service.recordReply(reply)]);

    const post = (await posts.findPostByMessage("discord", "msg-1"))!;
    expect(await posts.listAnswers(post.id)).toHaveLength(1);
    const plan = JSON.parse(
      await readFile(join(repoPath, PLAN_DIR_REL, "0123456789abcdef.json"), "utf8"),
    ) as { reviewAnswers: unknown[] };
    expect(plan.reviewAnswers).toHaveLength(1);
  });

  it("同時に届いた別々の回答を plan と台帳の両方に残す", async () => {
    const { service, posts } = await makeService({ repoPath });
    await service.request({ trigger: "plan", code: "Cc" });

    await Promise.all([1, 2].map((id) => service.recordReply({
      platform: "discord",
      messageId: "msg-1",
      authorId: String(id),
      text: `回答 ${id}`,
      source: `discord:c/reply-${id}`,
    })));

    const post = (await posts.findPostByMessage("discord", "msg-1"))!;
    expect(await posts.listAnswers(post.id)).toHaveLength(2);
    const plan = JSON.parse(
      await readFile(join(repoPath, PLAN_DIR_REL, "0123456789abcdef.json"), "utf8"),
    ) as { reviewAnswers: unknown[] };
    expect(plan.reviewAnswers).toHaveLength(2);
  });
});
