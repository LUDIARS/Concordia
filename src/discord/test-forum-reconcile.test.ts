import { describe, expect, it, vi } from "vitest";
import type { DiscordTestSurfaceRow, DiscordTestSurfacesRepo } from "../db/discord-test-surfaces-repo.js";
import type { RevisorLocalPrDetail, RevisorOpenLocalPr } from "../pr/revisor-test-workflow-client.js";
import {
  buildTestForumCandidates,
  reconcileTestForum,
  type TestForumCandidate,
  type TestForumQaHooks,
  type TestForumSurfaceAdapter,
} from "./test-forum-reconcile.js";

function detail(overrides: Partial<RevisorLocalPrDetail> = {}): RevisorLocalPrDetail {
  return {
    author: "neco",
    headRef: "feat/forum",
    baseRef: "main",
    body: null,
    decisionState: "auto_ok",
    decisionLabel: "自動マージ可",
    blockers: [],
    riskScore: 12,
    riskThreshold: 30,
    riskBandLabel: "low",
    runtimeVerificationRequired: false,
    testsPassed: 3,
    testsRan: 3,
    failedTests: [],
    reviewError: null,
    securityStatus: "passed",
    mergeable: true,
    autoMerge: null,
    ...overrides,
  };
}

function openPr(overrides: Partial<RevisorOpenLocalPr> = {}): RevisorOpenLocalPr {
  return {
    id: "local-pr-42",
    repository: "LUDIARS/Concordia",
    number: 42,
    title: "Test Forum",
    headRef: "feat/test-forum",
    headSha: "sha-head",
    reviewedHeadSha: "sha-1",
    repositoryRootPath: "E:/Document/Ars/Concordia",
    checkStatus: "test_ok",
    sessionId: "sess-1",
    detail: detail(),
    ...overrides,
  };
}

function candidate(overrides: Partial<RevisorOpenLocalPr> = {}): TestForumCandidate {
  return buildTestForumCandidates([openPr(overrides)])[0];
}

function surface(overrides: Partial<DiscordTestSurfaceRow> = {}): DiscordTestSurfaceRow {
  return {
    id: 7,
    scope: "",
    repo_origin: "LUDIARS/Concordia",
    pr_number: 42,
    head_sha: "sha-1",
    repo_root_path: "E:/Document/Ars/Concordia",
    head_branch: "feat/test-forum",
    worktree_path: null,
    thread_id: "thread-old",
    status: "open",
    created_at: 1,
    closed_at: null,
    close_reason: null,
    content_hash: null,
    qa_run_id: null,
    run_state: "candidate",
    provider: "codex",
    model: "sol",
    effort: "xhigh",
    session_id: null,
    local_pr_id: null,
    controls_message_id: null,
    check_status: null,
    ...overrides,
  };
}

function harness(open: DiscordTestSurfaceRow[] = []) {
  const rows = [...open];
  const surfaces: DiscordTestSurfacesRepo = {
    listRecordedPrKeys: vi.fn(async () => rows.map((row) => ({ repoOrigin: row.repo_origin, prNumber: row.pr_number }))),
    listOpen: vi.fn(async () => rows.filter((row) => row.status === "open")),
    listClosed: vi.fn(async () => rows.filter((row) => row.status === "closed")),
    create: vi.fn(async (input) => {
      const row = surface({
        id: rows.length + 10,
        head_sha: input.headSha,
        repo_root_path: input.repoRootPath,
        head_branch: input.headBranch,
        thread_id: input.threadId,
        worktree_path: input.worktreePath,
        content_hash: input.contentHash,
        check_status: input.checkStatus,
      });
      rows.push(row);
      return row;
    }),
    updateContent: vi.fn(async (id, input) => {
      const row = rows.find((entry) => entry.id === id);
      if (row) {
        row.head_sha = input.headSha;
        row.content_hash = input.contentHash;
        row.check_status = input.checkStatus;
      }
    }),
    setQaRun: vi.fn(async (id, qaRunId) => {
      const row = rows.find((entry) => entry.id === id);
      if (row) row.qa_run_id = qaRunId;
    }),
    close: vi.fn(async (id, reason) => {
      const row = rows.find((entry) => entry.id === id);
      if (row) {
        row.status = "closed";
        row.close_reason = reason;
      }
    }),
    findOpen: vi.fn(async (id) => rows.find((entry) => entry.id === id && entry.status === "open") ?? null),
    updateRunConfig: vi.fn(),
    markStarting: vi.fn(async () => true),
    resetStarting: vi.fn(),
    markTesting: vi.fn(),
    setLocalPrId: vi.fn(),
    claimMerge: vi.fn(async () => false),
    releaseMerge: vi.fn(),
    markMerged: vi.fn(),
    setControlsMessageId: vi.fn(async (id, messageId) => {
      const row = rows.find((entry) => entry.id === id);
      if (row) row.controls_message_id = messageId;
    }),
    clearControlsMessageId: vi.fn(async (id) => {
      const row = rows.find((entry) => entry.id === id);
      if (row) row.controls_message_id = null;
    }),
  };
  const adapter: TestForumSurfaceAdapter = {
    create: vi.fn(async () => ({ threadId: `thread-${rows.length + 1}` })),
    update: vi.fn(async () => undefined),
    render: vi.fn(async (row) => ({ controlsMessageId: `controls-${row.id}` })),
    refreshControls: vi.fn(async () => undefined),
    clearControls: vi.fn(async () => undefined),
    postStatusChange: vi.fn(async () => undefined),
    postMerged: vi.fn(async () => undefined),
    close: vi.fn(async () => undefined),
  };
  const qa: TestForumQaHooks = {
    start: vi.fn(async () => "run-qa-1"),
    end: vi.fn(async () => undefined),
  };
  return { surfaces, adapter, qa, rows };
}

describe("review report delivery lifecycle", () => {
  const terminal = { pullRequestId: "local-pr-42", reviewReportVersion: 1,
    repoOrigin: "LUDIARS/Concordia", prNumber: 42, status: "merged" as const, mergeCommitSha: "merged-sha" };
  const finalDetail = () => detail({ reviewReport: { version: 1, attemptId: "job-1", headSha: "sha-head", entries: [] } });

  it("backfills a quick terminal review once and posts its final detail before closing", async () => {
    const h = harness();
    h.adapter.postReviewReport = vi.fn(async () => undefined);
    const getTerminalDetail = vi.fn(async () => finalDetail());
    const input = { ...h, candidates: [], terminalPullRequests: [terminal], getTerminalDetail };
    expect((await reconcileTestForum(input)).created).toBe(1);
    expect(h.adapter.postReviewReport).toHaveBeenCalledTimes(1);
    expect((await reconcileTestForum(input)).closed).toBe(1);
    expect(h.adapter.postReviewReport).toHaveBeenCalledTimes(2);
    expect((await reconcileTestForum(input)).created).toBe(0);
    expect(h.adapter.create).toHaveBeenCalledTimes(1);
  });

  it("closes a thread whose PR left the subsidiary's project scope, without a final report (2026-10-06)", async () => {
    const h = harness([surface()]);
    h.adapter.postReviewReport = vi.fn(async () => undefined);
    const getTerminalDetail = vi.fn(async () => { throw new Error("must not be called"); });
    const result = await reconcileTestForum({ ...h, candidates: [], terminalPullRequests: [], getTerminalDetail, isInScope: () => false });
    expect(result.closed).toBe(1);
    expect(h.adapter.close).toHaveBeenCalledWith(expect.anything(), "candidate-unavailable");
    expect(h.adapter.postReviewReport).not.toHaveBeenCalled();
    expect(getTerminalDetail).not.toHaveBeenCalled();
    expect(h.rows[0].status).toBe("closed");
  });

  it("keeps a thread open when terminal detail fails", async () => {
    const h = harness([surface()]);
    h.adapter.postReviewReport = vi.fn(async () => undefined);
    const result = await reconcileTestForum({ ...h, candidates: [], terminalPullRequests: [terminal],
      getTerminalDetail: async () => { throw new Error("unavailable"); } });
    expect(result.failed).toBe(1);
    expect(h.adapter.close).not.toHaveBeenCalled();
    expect(h.rows[0].status).toBe("open");
  });

  it("retries a partial report without creating another thread or advancing its hash", async () => {
    const h = harness();
    h.adapter.postReviewReport = vi.fn().mockRejectedValueOnce(new Error("delivery lost")).mockResolvedValue(undefined);
    const input = { ...h, candidates: [candidate()] };
    expect((await reconcileTestForum(input)).failed).toBe(1);
    expect(h.rows[0].content_hash).toBeNull();
    expect((await reconcileTestForum(input)).updated).toBe(1);
    expect(h.rows[0].content_hash).toBe(input.candidates[0].contentHash);
    expect(h.adapter.create).toHaveBeenCalledTimes(1);
  });
});

describe("buildTestForumCandidates", () => {
  it("projects every open local PR (any check status) with its detail and mentions", () => {
    const mentions = new Map([["sess-1", ["111", "222"]]]);
    const [built] = buildTestForumCandidates([openPr({ checkStatus: "failed" })], mentions);
    expect(built.repoOrigin).toBe("LUDIARS/Concordia");
    expect(built.prNumber).toBe(42);
    expect(built.checkStatus).toBe("failed");
    expect(built.headBranch).toBe("feat/test-forum");
    expect(built.detail?.decisionLabel).toBe("自動マージ可");
    expect(built.mentionUserIds).toEqual(["111", "222"]);
    expect(built.contentHash).toMatch(/^[0-9a-f]{64}$/);
  });

  it("uses the raw head when the PR has not been reviewed yet", () => {
    const [built] = buildTestForumCandidates([openPr({ reviewedHeadSha: null, checkStatus: "queued" })]);
    expect(built.headSha).toBe("sha-head");
  });

  it("changes the content hash when the check status changes, and ignores mentions", () => {
    const a = buildTestForumCandidates([openPr()], new Map([["sess-1", ["111"]]]))[0];
    const b = buildTestForumCandidates([openPr()], new Map())[0];
    const c = buildTestForumCandidates([openPr({ checkStatus: "failed" })])[0];
    expect(a.contentHash).toBe(b.contentHash);
    expect(a.contentHash).not.toBe(c.contentHash);
  });
});

describe("reconcileTestForum", () => {
  it("creates one surface for a newly registered PR without starting a QA session", async () => {
    const h = harness();
    const built = candidate({ checkStatus: "queued" });
    const result = await reconcileTestForum({ candidates: [built], ...h });
    expect(result).toEqual({ scanned: 0, kept: 0, updated: 0, created: 1, closed: 0, failed: 0 });
    expect(h.surfaces.create).toHaveBeenCalledWith(expect.objectContaining({
      contentHash: null,
      checkStatus: null,
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/test-forum",
    }));
    expect(h.surfaces.updateContent).toHaveBeenCalledWith(10, {
      headSha: "sha-head",
      contentHash: built.contentHash,
      checkStatus: "queued",
    });
    // テストセッションの起動点はボタン / スレッド投稿。 掲載だけでは起動しない。
    expect(h.qa.start).not.toHaveBeenCalled();
    // 審査前の候補には操作面 (テスト開始/マージ) を出さない。
    expect(h.adapter.render).not.toHaveBeenCalled();
  });

  // メンション解決は session_events の同期走査。 候補全件ぶん先に引くと、 新規掲載が
  // 0 件の周期でも候補数ぶん走査してしまい、 それが reconcile の所要時間のほぼ全部だった
  // ([[2026-09-03-test-forum-reconcile-event-loop-stall]] Phase 2)。
  it("resolves mentions only for the candidates it actually posts", async () => {
    const kept = surface({ content_hash: "unchanged", check_status: "test_ok" });
    const h = harness([kept]);
    const keptCandidate = { ...candidate(), contentHash: "unchanged" };
    const fresh = candidate({ id: "local-pr-43", number: 43, sessionId: "sess-new" });
    const resolveMentions = vi.fn(() => ["user-1"]);

    const result = await reconcileTestForum({
      candidates: [keptCandidate, fresh],
      resolveMentions,
      ...h,
    });

    expect(result.created).toBe(1);
    expect(result.kept).toBe(1);
    // 掲載済みの候補では 1 度も引かない。
    expect(resolveMentions).toHaveBeenCalledTimes(1);
    expect(resolveMentions).toHaveBeenCalledWith("sess-new");
    expect(h.adapter.create).toHaveBeenCalledWith(expect.objectContaining({
      prNumber: 43,
      mentionUserIds: ["user-1"],
    }));
  });

  it("posts without mentions when the candidate has no submitting session", async () => {
    const h = harness();
    const resolveMentions = vi.fn(() => ["user-1"]);

    await reconcileTestForum({
      candidates: [candidate({ sessionId: null })],
      resolveMentions,
      ...h,
    });

    expect(resolveMentions).not.toHaveBeenCalled();
    expect(h.adapter.create).toHaveBeenCalledWith(expect.objectContaining({ mentionUserIds: [] }));
  });

  it("resolves a shared submitting session once per reconcile", async () => {
    const h = harness();
    const resolveMentions = vi.fn(() => ["user-1"]);

    await reconcileTestForum({
      candidates: [
        candidate({ id: "local-pr-43", number: 43, sessionId: "sess-shared" }),
        candidate({ id: "local-pr-44", number: 44, sessionId: "sess-shared" }),
      ],
      resolveMentions,
      ...h,
    });

    expect(resolveMentions).toHaveBeenCalledTimes(1);
    expect(h.adapter.create).toHaveBeenCalledTimes(2);
    expect(h.adapter.create).toHaveBeenNthCalledWith(1, expect.objectContaining({
      prNumber: 43,
      mentionUserIds: ["user-1"],
    }));
    expect(h.adapter.create).toHaveBeenNthCalledWith(2, expect.objectContaining({
      prNumber: 44,
      mentionUserIds: ["user-1"],
    }));
  });

  it("attaches the control message only to a Test OK candidate", async () => {
    const h = harness();
    const passed = candidate({ checkStatus: "test_ok" });
    await reconcileTestForum({ candidates: [passed], ...h });
    expect(h.surfaces.setControlsMessageId).toHaveBeenCalledWith(10, "controls-10");
    // 最初の同期より先に審査が終わっていても「テスト開始OK / マージOK」の投稿を落とさない。
    expect(h.adapter.postStatusChange).toHaveBeenCalledWith(expect.anything(), passed);

    const blocked = harness();
    await reconcileTestForum({
      candidates: [candidate({ detail: detail({ mergeable: false }) })],
      ...blocked,
    });
    expect(blocked.adapter.render).not.toHaveBeenCalled();
  });

  it("removes existing controls when a candidate is no longer mergeable", async () => {
    const previous = candidate();
    const h = harness([surface({
      content_hash: previous.contentHash,
      check_status: "test_ok",
      controls_message_id: "controls-7",
    })]);
    const blocked = candidate({ detail: detail({ mergeable: false }) });

    await reconcileTestForum({ candidates: [blocked], ...h });

    expect(h.adapter.clearControls).toHaveBeenCalledWith(expect.objectContaining({ id: 7 }));
    expect(h.surfaces.clearControlsMessageId).toHaveBeenCalledWith(7);
    expect(h.adapter.render).not.toHaveBeenCalled();
  });

  it("retries the initial settled-status post when Discord rejects it", async () => {
    const h = harness();
    const passed = candidate({ checkStatus: "test_ok" });
    (h.adapter.postStatusChange as ReturnType<typeof vi.fn>)
      .mockRejectedValueOnce(new Error("rate limited"));

    const first = await reconcileTestForum({ candidates: [passed], ...h });
    expect(first).toMatchObject({ created: 1, failed: 1 });
    expect(h.rows[0]).toMatchObject({ content_hash: null, check_status: null });

    const second = await reconcileTestForum({ candidates: [passed], ...h });
    expect(second).toMatchObject({ updated: 1, failed: 0 });
    expect(h.rows[0]).toMatchObject({
      content_hash: passed.contentHash,
      check_status: "test_ok",
    });
    expect(h.adapter.postStatusChange).toHaveBeenCalledTimes(2);
  });

  it("closes a surface and ends its QA session when the PR leaves the open list", async () => {
    const h = harness([surface({ qa_run_id: "run-qa-9" })]);
    const result = await reconcileTestForum({ candidates: [], ...h });
    expect(result.closed).toBe(1);
    expect(h.adapter.close).toHaveBeenCalledWith(expect.anything(), "candidate-unavailable");
    expect(h.qa.end).toHaveBeenCalledWith(expect.objectContaining({ qa_run_id: "run-qa-9" }));
    expect(h.adapter.create).not.toHaveBeenCalled();
  });

  it("announces a confirmed merge before closing the thread and its QA session", async () => {
    const h = harness([surface({ qa_run_id: "run-qa-9" })]);
    const terminal = {
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 42,
      status: "merged" as const,
      mergeCommitSha: "a".repeat(40),
    };
    await reconcileTestForum({ candidates: [], terminalPullRequests: [terminal], ...h });
    expect(h.adapter.postMerged).toHaveBeenCalledWith(expect.anything(), terminal);
    expect(h.adapter.close).toHaveBeenCalledWith(expect.anything(), "merged");
    expect(h.qa.end).toHaveBeenCalledWith(expect.objectContaining({ qa_run_id: "run-qa-9" }));
    expect((h.adapter.postMerged as ReturnType<typeof vi.fn>).mock.invocationCallOrder[0])
      .toBeLessThan((h.adapter.close as ReturnType<typeof vi.fn>).mock.invocationCallOrder[0]);
  });

  it("refreshes a changed post by editing and announces a review pass", async () => {
    const stale = candidate({ checkStatus: "running" });
    const h = harness([surface({ content_hash: stale.contentHash, check_status: "running", controls_message_id: "c-1" })]);
    const fresh = candidate({ checkStatus: "test_ok" });
    const result = await reconcileTestForum({ candidates: [fresh], ...h });
    expect(result).toEqual({ scanned: 1, kept: 1, updated: 1, created: 0, closed: 0, failed: 0 });
    expect(h.adapter.update).toHaveBeenCalledWith(expect.anything(), fresh);
    // 審査の決着 (running → test_ok) はスレッドへ通常メッセージで知らせる。
    expect(h.adapter.postStatusChange).toHaveBeenCalledWith(expect.anything(), fresh);
    expect(h.surfaces.updateContent).toHaveBeenCalledWith(7, {
      headSha: "sha-head",
      contentHash: fresh.contentHash,
      checkStatus: "test_ok",
    });
    expect(h.adapter.close).not.toHaveBeenCalled();
    expect(h.qa.start).not.toHaveBeenCalled();
  });

  it("announces both actual review start and review failure", async () => {
    const queued = candidate({ checkStatus: "queued" });
    const h = harness([surface({ content_hash: queued.contentHash, check_status: "queued" })]);
    await reconcileTestForum({ candidates: [candidate({ checkStatus: "running" })], ...h });
    expect(h.adapter.postStatusChange).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ checkStatus: "running" }));

    const running = candidate({ checkStatus: "running" });
    const h2 = harness([surface({ content_hash: running.contentHash, check_status: "running" })]);
    const failed = candidate({ checkStatus: "failed" });
    await reconcileTestForum({ candidates: [failed], ...h2 });
    expect(h2.adapter.postStatusChange).toHaveBeenCalledWith(expect.anything(), failed);
  });

  it("leaves an unchanged post alone (no Discord edit)", async () => {
    const built = candidate();
    const h = harness([surface({ content_hash: built.contentHash, check_status: "test_ok", controls_message_id: "c-1" })]);
    const result = await reconcileTestForum({ candidates: [built], ...h });
    expect(result).toEqual({ scanned: 1, kept: 1, updated: 0, created: 0, closed: 0, failed: 0 });
    expect(h.adapter.update).not.toHaveBeenCalled();
  });

  it("backfills controls onto Test OK surfaces posted before the controls existed", async () => {
    const built = candidate();
    const h = harness([surface({ content_hash: built.contentHash, check_status: "test_ok" })]);
    const result = await reconcileTestForum({ candidates: [built], ...h });
    expect(result).toEqual({ scanned: 1, kept: 1, updated: 0, created: 0, closed: 0, failed: 0 });
    expect(h.surfaces.setControlsMessageId).toHaveBeenCalledWith(7, "controls-7");
  });

  it("keeps reconciling when a kept thread can no longer be rendered", async () => {
    const built = candidate();
    const h = harness([surface({ content_hash: built.contentHash, check_status: "test_ok" })]);
    (h.adapter.render as ReturnType<typeof vi.fn>).mockRejectedValueOnce(new Error("thread deleted"));
    const result = await reconcileTestForum({ candidates: [built], ...h });
    expect(result.kept).toBe(1);
    expect(result.failed).toBe(1);
    expect(h.surfaces.setControlsMessageId).not.toHaveBeenCalled();
  });

  it("keeps reconciling the other posts when one Discord edit fails", async () => {
    const stale = candidate({ checkStatus: "running" });
    const h = harness([surface({ content_hash: stale.contentHash, check_status: "running", controls_message_id: "c-1" })]);
    h.adapter.update = vi.fn(async () => {
      throw new Error("thread is archived");
    });
    const fresh = candidate({ checkStatus: "test_ok" });
    const other = buildTestForumCandidates([openPr({ id: "local-pr-43", number: 43 })])[0];
    const warn = vi.fn();
    const result = await reconcileTestForum({ candidates: [fresh, other], ...h, log: { warn } });
    // 失敗した投稿は kept のまま (二重投稿しない) で DB も据え置き、 次周期で再試行する。
    expect(result).toEqual({ scanned: 1, kept: 1, updated: 0, created: 1, closed: 0, failed: 1 });
    expect(h.surfaces.updateContent).not.toHaveBeenCalledWith(7, expect.anything());
    expect(h.adapter.create).toHaveBeenCalledTimes(1);
    expect(warn).toHaveBeenCalled();
  });

  it("replaces a legacy surface without a safe spawn target", async () => {
    const legacy = surface({
      worktree_path: "E:/Document/Ars/Concordia-test-forum",
      repo_root_path: null,
      head_branch: null,
    });
    const h = harness([legacy]);
    const result = await reconcileTestForum({ candidates: [candidate()], ...h });
    expect(result).toEqual({ scanned: 1, kept: 0, updated: 0, created: 1, closed: 1, failed: 0 });
    expect(h.adapter.close).toHaveBeenCalledWith(expect.anything(), "spawn-target-updated");
  });

  it("draws controls from the current row so an accepted merge does not bring its button back", async () => {
    const built = candidate();
    const h = harness([surface({
      content_hash: built.contentHash, check_status: "test_ok", run_state: "merging", session_id: "sess-1",
    })]);
    // 周期の始めに読んだ行はまだ testing (受付はその後に DB へ書かれた)。
    h.surfaces.listOpen = vi.fn(async () => h.rows.map((row) => ({ ...row, run_state: "testing" as const })));

    await reconcileTestForum({ candidates: [built], ...h });

    expect(h.adapter.render).toHaveBeenCalledWith(expect.objectContaining({ id: 7, run_state: "merging" }));
  });

  it("redraws controls when a merge is accepted while the controls post is being sent", async () => {
    const built = candidate();
    const h = harness([surface({
      content_hash: built.contentHash, check_status: "test_ok", run_state: "testing", session_id: "sess-1",
    })]);
    h.adapter.render = vi.fn(async (row: DiscordTestSurfaceRow) => {
      h.rows[0].run_state = "merging";
      return { controlsMessageId: `controls-${row.id}` };
    });

    await reconcileTestForum({ candidates: [built], ...h });

    expect(h.adapter.refreshControls).toHaveBeenCalledWith(expect.objectContaining({
      id: 7, run_state: "merging", controls_message_id: "controls-7",
    }));
  });

  it("keeps a merge claim with an unknown result instead of re-enabling the merge", async () => {
    const built = candidate();
    const h = harness([surface({
      content_hash: built.contentHash, check_status: "test_ok", run_state: "merging",
      session_id: "sess-1", controls_message_id: "controls-7",
    })]);

    const result = await reconcileTestForum({ candidates: [built], ...h });

    expect(result.failed).toBe(0);
    expect(h.surfaces.releaseMerge).not.toHaveBeenCalled();
    expect(h.adapter.render).not.toHaveBeenCalled();
    expect(h.adapter.refreshControls).not.toHaveBeenCalled();
    expect(h.rows[0].run_state).toBe("merging");
  });
});
