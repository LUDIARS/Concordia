import { describe, expect, it, vi } from "vitest";

import { planLocalPrSubmission, submitSessionLocalPr } from "./local-pr-submission.js";
import type { RevisorLocalPrGateway } from "./revisor-local-pr-client.js";

const REGISTRATIONS = [
  { repository: "LUDIARS/Concordia", rootPath: "E:/Document/Ars/Concordia", baseRef: "main" },
];

function plan(overrides: Partial<Parameters<typeof planLocalPrSubmission>[0]> = {}) {
  return planLocalPrSubmission({
    repository: "LUDIARS/Concordia",
    branch: "feat/thing",
    registrations: REGISTRATIONS,
    openPullRequests: [],
    hasCommits: true,
    ...overrides,
  });
}

describe("planLocalPrSubmission", () => {
  // 公開経路 (team settings `revisor_lane`) は提出可否の入力ではない。 GitHub lane の
  // チームでも事前審査へ出す — 判定に lane を持ち込むと審査を飛ばす経路が復活する。
  it("submits a branch that has commits in a registered repository", () => {
    expect(plan()).toEqual({
      submit: true,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      baseRef: "main",
    });
  });

  it("names a reason instead of skipping silently", () => {
    expect(plan({ branch: null })).toEqual({ submit: false, reason: "no_branch" });
    expect(plan({ branch: "main" })).toEqual({ submit: false, reason: "on_base_branch" });
    expect(plan({ hasCommits: false })).toEqual({ submit: false, reason: "no_commits" });
    expect(plan({ repository: "LUDIARS/Unregistered" }))
      .toEqual({ submit: false, reason: "repository_not_registered" });
    expect(plan({ repository: null }))
      .toEqual({ submit: false, reason: "repository_not_registered" });
  });

  it("does not submit the same branch twice while a local PR is open", () => {
    const openPullRequests = [{
      id: "pr-1",
      number: 1,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "queued",
    }];
    expect(plan({ openPullRequests })).toEqual({ submit: false, reason: "already_open" });
    // マージ済みの同名ブランチは再提出を妨げない。
    expect(plan({ openPullRequests: [{ ...openPullRequests[0], status: "merged" }] }).submit).toBe(true);
  });

  it("promotes a queued duplicate only for its submitting session after explicit fast-lane opt-in", () => {
    const openPullRequests = [{
      id: "pr-1",
      number: 1,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "queued",
      sessionId: "s-1",
    }];
    expect(plan({ openPullRequests, fastLane: false }))
      .toEqual({ submit: false, reason: "already_open" });
    expect(plan({ openPullRequests, sessionId: "s-1", fastLane: true }))
      .toEqual({ submit: false, promote: true, pullRequestId: "pr-1" });
    expect(plan({ openPullRequests, sessionId: "s-2", fastLane: true }))
      .toEqual({ submit: false, reason: "already_open" });
  });

  it("retries a failed open local PR instead of creating a duplicate", () => {
    expect(plan({ openPullRequests: [{
      id: "pr-1",
      number: 1,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "failed",
    }] })).toEqual({ submit: false, retry: true, pullRequestId: "pr-1" });
  });

  it("matches the repository and base ref case-insensitively", () => {
    expect(plan({ repository: "ludiars/concordia" }).submit).toBe(true);
    expect(plan({ branch: "MAIN" })).toEqual({ submit: false, reason: "on_base_branch" });
  });

  // sessions.repo_origin は `git config --get remote.origin.url` の生値。 owner/repo に
  // 正規化せず比較すると全セッションが未登録扱いになり、 レビューが 1 件も発火しない。
  it("matches a session repo_origin that is a remote URL against an owner/repo registration", () => {
    expect(plan({ repository: "https://github.com/LUDIARS/Concordia.git" }).submit).toBe(true);
    expect(plan({ repository: "https://github.com/LUDIARS/Concordia" }).submit).toBe(true);
    expect(plan({ repository: "git@github.com:LUDIARS/Concordia.git" }).submit).toBe(true);
    // 別リポの URL は取り違えない。
    expect(plan({ repository: "git@github.com:LUDIARS/Memoria.git" }))
      .toEqual({ submit: false, reason: "repository_not_registered" });
  });

  it("detects an already-open PR regardless of the repository notation", () => {
    const openPullRequests = [{
      id: "pr-1",
      number: 1,
      repository: "https://github.com/LUDIARS/Concordia.git",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "queued",
    }];
    expect(plan({ openPullRequests })).toEqual({ submit: false, reason: "already_open" });
  });

});

function gateway(overrides: Partial<RevisorLocalPrGateway> = {}): RevisorLocalPrGateway {
  return {
    listRepositories: async () => REGISTRATIONS,
    listLocalPullRequests: async () => [],
    submitLocalPullRequest: async (input) => ({
      id: "pr-9",
      number: 9,
      repository: input.repository,
      headRef: input.headRef,
      status: "open",
      checkStatus: "queued",
    }),
    retryLocalPullRequest: async (id) => ({
      id,
      number: 9,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "queued",
    }),
    promoteLocalPullRequest: async (id) => ({
      id,
      number: 9,
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      status: "open",
      checkStatus: "queued",
      reviewLane: "fast",
    }),
    ...overrides,
  };
}

const log = { info: () => {}, warn: () => {} };
const PR_CONTENT = {
  title: "PR 内容の構造化契約を追加する",
  body: [
    "## 実装内容",
    "- task md の設計を PR 本文へ写す。",
    "",
    "## 受け入れ条件",
    "- 実装内容と受け入れ条件が独立して読める。",
  ].join("\n"),
};

describe("submitSessionLocalPr", () => {
  const request = {
    sessionId: "s-1",
    repoPath: "E:/Document/Ars/Concordia",
    repository: "LUDIARS/Concordia",
    branch: "feat/thing",
  };

  it("preserves Revisor's submission result when the OS build hook fails", async () => {
    const onReviewSubmitted = vi.fn(async () => { throw new Error("build unavailable"); });
    const warn = vi.fn();
    const result = await submitSessionLocalPr({
      revisor: gateway(),
      listBranchCommits: async () => ["feat: 変更"],
      onReviewSubmitted,
      log: { ...log, warn },
    }, request);

    expect(result).toMatchObject({ submitted: true, pullRequest: { status: "open", checkStatus: "queued" } });
    expect(onReviewSubmitted).toHaveBeenCalledWith(expect.objectContaining({ id: "pr-9" }), request.repoPath);
    await vi.waitFor(() => expect(warn).toHaveBeenCalledWith({ local_pr_id: "pr-9" }, "OS build planning failed"));
  });

  it("submits Japanese PR content built from the session task", async () => {
    let sent: { title: string; body: string } | null = null;
    const submitLocalPullRequest = vi.fn(async (input: { title: string; body: string }) => {
      sent = { title: input.title, body: input.body };
      return {
        id: "pr-9",
        number: 9,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open",
        checkStatus: "queued",
      };
    });
    const result = await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: 後の変更", "feat: 最初の変更"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);

    expect(result).toEqual({ submitted: true, pullRequest: expect.objectContaining({ id: "pr-9" }) });
    expect(submitLocalPullRequest).toHaveBeenCalledWith(expect.objectContaining({
      repository: "LUDIARS/Concordia",
      headRef: "feat/thing",
      baseRef: "main",
      sessionId: "s-1",
      title: "PR 内容の構造化契約を追加する",
      author: "concordia",
    }));
    expect(submitLocalPullRequest).not.toHaveBeenCalledWith(
      expect.objectContaining({ fastLane: true }),
    );
    expect(sent!.body).toContain("## 実装内容");
    expect(sent!.body).toContain("## 受け入れ条件");
    expect(sent!.body.indexOf("## 提出情報")).toBeGreaterThan(sent!.body.indexOf("## 受け入れ条件"));
    expect(sent!.body).toContain("s-1");
    expect(sent!.body).toContain("feat: 最初の変更");
  });

  it("carries an explicit per-session fast-lane opt-in", async () => {
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);
    await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: 早期確認"],
      log,
    }, { ...request, fastLane: true });
    expect(submitLocalPullRequest).toHaveBeenCalledWith(
      expect.objectContaining({ fastLane: true, sessionId: "s-1" }),
    );
  });

  it("moves the owning session's queued duplicate to the fast lane", async () => {
    const promoteLocalPullRequest = vi.fn(gateway().promoteLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({
        listLocalPullRequests: async () => [{
          id: "pr-9",
          number: 9,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "queued",
          sessionId: "s-1",
        }],
        promoteLocalPullRequest,
      }),
      listBranchCommits: async () => ["feat: 早期確認"],
      log,
    }, { ...request, fastLane: true });

    expect(promoteLocalPullRequest).toHaveBeenCalledWith("pr-9", "s-1");
    expect(result).toEqual({
      submitted: false,
      resubmitted: true,
      pullRequest: expect.objectContaining({ id: "pr-9", reviewLane: "fast" }),
    });
  });

  it("does not promote another session's queued duplicate", async () => {
    const promoteLocalPullRequest = vi.fn(gateway().promoteLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({
        listLocalPullRequests: async () => [{
          id: "pr-9",
          number: 9,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "queued",
          sessionId: "s-other",
        }],
        promoteLocalPullRequest,
      }),
      listBranchCommits: async () => ["feat: 早期確認"],
      log,
    }, { ...request, fastLane: true });

    expect(result).toEqual({ submitted: false, reason: "already_open" });
    expect(promoteLocalPullRequest).not.toHaveBeenCalled();
  });

  it("falls back when task-derived content violates the Japanese contract", async () => {
    const sent: Array<{ title: string; body: string }> = [];
    const submitLocalPullRequest = vi.fn(async (input: { title: string; body: string }) => {
      sent.push({ title: input.title, body: input.body });
      return {
        id: `pr-${sent.length}`,
        number: sent.length,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open" as const,
        checkStatus: "queued" as const,
      };
    });
    const invalidTaskContents = [
      { ...PR_CONTENT, title: "Structured PR content" },
      {
        title: PR_CONTENT.title,
        body: [
          "## 実装内容",
          "### PR 内容の構造化契約を追加する",
          "- Copy the task design.",
          "",
          "## 受け入れ条件",
          "### PR 内容の構造化契約を追加する",
          "- Keep sections separate.",
        ].join("\n"),
      },
    ];

    for (const taskContent of invalidTaskContents) {
      await submitSessionLocalPr({
        revisor: gateway({ submitLocalPullRequest }),
        listBranchCommits: async () => ["feat: 契約外の task をフォールバックする"],
        loadSessionTaskPrContent: async () => taskContent,
        log,
      }, request);
    }

    expect(sent).toHaveLength(2);
    for (const submission of sent) {
      expect(submission.title).toBe("feat: 契約外の task をフォールバックする");
      expect(submission.body).toContain("Concordia session");
      expect(submission.body).not.toContain("## 提出情報");
    }
  });

  it("falls back instead of truncating an oversized task before its acceptance section", async () => {
    let sent: { body: string } | null = null;
    const submitLocalPullRequest = vi.fn(async (input: { body: string }) => {
      sent = { body: input.body };
      return {
        id: "pr-large",
        number: 12,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open" as const,
        checkStatus: "queued" as const,
      };
    });

    await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: 過大な task を安全に扱う"],
      loadSessionTaskPrContent: async () => ({
        title: PR_CONTENT.title,
        body: `## 実装内容\n${"あ".repeat(66_000)}\n\n## 受け入れ条件\n- 条件を保持する。`,
      }),
      log,
    }, request);

    expect(sent!.body).toContain("Concordia session");
    expect(sent!.body).toContain("## 受け入れ条件");
    expect(sent!.body).not.toContain("## 提出情報");
  });

  it("does not leak the loader error or local path into warning logs", async () => {
    const warn = vi.fn();

    await submitSessionLocalPr({
      revisor: gateway(),
      listBranchCommits: async () => ["feat: 読み込み失敗を処理する"],
      loadSessionTaskPrContent: async () => { throw new Error("credential=do-not-log"); },
      log: { info: vi.fn(), warn },
    }, request);

    expect(warn).toHaveBeenCalledWith({
      session_id: "s-1",
      error_type: "Error",
    }, "task md からの PR 内容生成に失敗した");
    expect(JSON.stringify(warn.mock.calls)).not.toContain("do-not-log");
    expect(JSON.stringify(warn.mock.calls)).not.toContain(request.repoPath);
  });

  it("uses the author's PR content verbatim instead of generating a body", async () => {
    let sent: { title: string; body: string } | null = null;
    const submitLocalPullRequest = vi.fn(async (input: { title: string; body: string }) => {
      sent = { title: input.title, body: input.body };
      return {
        id: "pr-10",
        number: 10,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open",
        checkStatus: "queued",
      };
    });
    const authored = "## 実装内容\n\n本文を渡せるようにした。\n\n## 受け入れ条件\n\n本文がそのまま届く。";

    await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: 本文を渡す"],
      log,
    }, { ...request, prContent: authored });

    expect(sent!.body).toBe(authored);
    // 由来の説明行や「コミット:」の並びが混ざると、書き手が組んだ見出し構造が崩れる。
    expect(sent!.body).not.toContain("Concordia session");
    expect(sent!.body).not.toContain("コミット:");
    // タイトルは従来どおり最新コミット件名。
    expect(sent!.title).toBe("feat: 本文を渡す");
  });

  it("falls back to the generated body when the supplied content is blank", async () => {
    let sent: { body: string } | null = null;
    const submitLocalPullRequest = vi.fn(async (input: { title: string; body: string }) => {
      sent = { body: input.body };
      return {
        id: "pr-11",
        number: 11,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open",
        checkStatus: "queued",
      };
    });

    await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: x"],
      log,
    }, { ...request, prContent: "   \n  " });

    expect(sent!.body).toContain("Concordia session");
  });

  // Revisor の PR 内容契約 (`local-contracts.mjs` の `prContent`) を満たさない本文は
  // 400 で拒否され、Cc 経由の提出が全セッションで止まる (2026-08-10 に発生)。
  // 節の有無だけでなく「非空かつ日本語を含む」ところまで見る — 契約の判定条件がそれ。
  it("emits title and body that satisfy the Revisor PR content contract", async () => {
    const sent: Array<{ title: string; body: string }> = [];
    const submitLocalPullRequest = vi.fn(async (input: { title: string; body: string }) => {
      sent.push({ title: input.title, body: input.body });
      return {
        id: "pr-9",
        number: 9,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open" as const,
        checkStatus: "queued" as const,
      };
    });
    // 件名が英語だけでも日本語判定を満たすこと (箇条書きだけに頼らない)。
    await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["fix(log): drop a repeated line"],
      log,
    }, request);

    const japanese = /[぀-ヿ㐀-鿿]/;
    expect(japanese.test(sent[0]!.title), "title must contain Japanese").toBe(true);
    expect(sent[0]!.title).toBe("変更: fix(log): drop a repeated line");
    for (const heading of ["実装内容", "受け入れ条件"]) {
      const section = sent[0]!.body.split(new RegExp(`^##\\s+${heading}\\s*$`, "m"))[1] ?? "";
      const content = section.split(/^##\s+/m)[0]!.trim();
      expect(content, `## ${heading} must not be empty`).not.toBe("");
      expect(japanese.test(content), `## ${heading} must contain Japanese`).toBe(true);
    }
  });

  it("submits even when optional source-link resolution fails", async () => {
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);
    const warn = vi.fn();

    const result = await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      resolveSourceLinks: async () => { throw new Error("Slack unavailable"); },
      log: { info: vi.fn(), warn },
    }, request);

    expect(result.submitted).toBe(true);
    expect(submitLocalPullRequest).toHaveBeenCalledWith(expect.objectContaining({ sourceLinks: [] }));
    expect(warn).toHaveBeenCalledWith(
      expect.objectContaining({ session_id: "s-1", err: "Slack unavailable" }),
      "local PR source-link resolution failed",
    );
  });

  // 実際の session.repo_origin はこの形で来る。 ここが素通しだと自動提出は永久に
  // repository_not_registered で止まる。
  it("resolves the base ref for a session whose repo_origin is a remote URL", async () => {
    const listBranchCommits = vi.fn(async () => ["feat: x"]);
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({ submitLocalPullRequest }),
      listBranchCommits,
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, { ...request, repository: "git@github.com:LUDIARS/Concordia.git" });

    expect(result.submitted).toBe(true);
    expect(listBranchCommits).toHaveBeenCalledWith("E:/Document/Ars/Concordia", "main", "feat/thing");
    expect(submitLocalPullRequest).toHaveBeenCalledWith(expect.objectContaining({
      repository: "LUDIARS/Concordia",
      baseRef: "main",
      headRef: "feat/thing",
      sessionId: "s-1",
    }));
  });

  it("does not call git when the repository is not registered", async () => {
    const listBranchCommits = vi.fn(async () => ["x"]);
    const result = await submitSessionLocalPr({
      revisor: gateway(),
      listBranchCommits,
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, { ...request, repository: "LUDIARS/Unregistered" });

    expect(result).toEqual({ submitted: false, reason: "repository_not_registered" });
    expect(listBranchCommits).not.toHaveBeenCalled();
  });

  it("skips a branch with no commits ahead of the base", async () => {
    const result = await submitSessionLocalPr({
      revisor: gateway(),
      listBranchCommits: async () => [],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(result).toEqual({ submitted: false, reason: "no_commits" });
  });

  it("retries a failed local PR without submitting a second one", async () => {
    const retryLocalPullRequest = vi.fn(gateway().retryLocalPullRequest);
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({
        listLocalPullRequests: async () => [{
          id: "pr-9",
          number: 9,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "action_required",
        }],
        retryLocalPullRequest,
        submitLocalPullRequest,
      }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);

    expect(result).toEqual({ submitted: false, resubmitted: true, pullRequest: expect.objectContaining({ id: "pr-9" }) });
    expect(retryLocalPullRequest).toHaveBeenCalledWith("pr-9", request.sessionId);
    expect(submitLocalPullRequest).not.toHaveBeenCalled();
  });

  it("does not promote a retried PR unless it belongs to the requesting session", async () => {
    const promoteLocalPullRequest = vi.fn(gateway().promoteLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({
        listLocalPullRequests: async () => [{
          id: "pr-9",
          number: 9,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "failed",
          sessionId: "s-other",
        }],
        retryLocalPullRequest: async () => ({
          id: "pr-9",
          number: 9,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "queued",
          sessionId: "s-other",
        }),
        promoteLocalPullRequest,
      }),
      listBranchCommits: async () => ["feat: x"],
      log,
    }, { ...request, fastLane: true });

    expect(result).toEqual({
      submitted: false,
      resubmitted: true,
      pullRequest: expect.objectContaining({ id: "pr-9" }),
    });
    expect(promoteLocalPullRequest).not.toHaveBeenCalled();
  });

  // GitHub 公開予定のセッションでも事前審査を通す。 提出前に Revisor を読む経路が
  // 生きていることまで確認する (lane を理由に読まずに返していたのが元の挙動)。
  it("submits local PR for review even when the branch is destined for GitHub", async () => {
    const listRepositories = vi.fn(gateway().listRepositories);
    const listLocalPullRequests = vi.fn(gateway().listLocalPullRequests);
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);
    const result = await submitSessionLocalPr({
      revisor: gateway({ listRepositories, listLocalPullRequests, submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);

    expect(result).toMatchObject({ submitted: true });
    expect(listRepositories).toHaveBeenCalledOnce();
    expect(listLocalPullRequests).toHaveBeenCalledOnce();
    expect(submitLocalPullRequest).toHaveBeenCalledOnce();
  });

  // セッション終了処理をレビュー発火の失敗で壊さない。
  it("reports a failure instead of throwing", async () => {
    const result = await submitSessionLocalPr({
      revisor: gateway({
        submitLocalPullRequest: async () => { throw new Error("worktree is no longer clean"); },
      }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(result).toEqual({
      submitted: false,
      reason: "error",
      detail: "worktree is no longer clean",
    });
  });

  // 応答が消えても Revisor 側では PR ができている。 失敗と報告すると提出者が
  // 同じブランチを二重に出しに行く。
  it("reports the PR that exists when the submit response was lost", async () => {
    const aborted = new Error("This operation was aborted");
    aborted.name = "AbortError";
    let listed = 0;
    const result = await submitSessionLocalPr({
      revisor: gateway({
        listLocalPullRequests: async () => (listed++ === 0 ? [] : [{
          id: "pr-late",
          number: 42,
          repository: "LUDIARS/Concordia",
          headRef: "feat/thing",
          status: "open",
          checkStatus: "queued",
        }]),
        submitLocalPullRequest: async () => { throw aborted; },
      }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(result).toMatchObject({ submitted: true });
    expect(result.submitted && result.pullRequest.number).toBe(42);
  });

  it("still reports a failure when the lost response left no PR behind", async () => {
    const aborted = new Error("This operation was aborted");
    aborted.name = "AbortError";
    const result = await submitSessionLocalPr({
      revisor: gateway({
        submitLocalPullRequest: async () => { throw aborted; },
      }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(result).toMatchObject({ submitted: false, reason: "error" });
  });

  it("does not reconcile a transport error that happened before submission", async () => {
    const listLocalPullRequests = vi.fn()
      .mockRejectedValueOnce(new Error("fetch failed"))
      .mockResolvedValueOnce([{
        id: "unrelated-pr",
        number: 42,
        repository: "LUDIARS/Concordia",
        headRef: "feat/thing",
        status: "open",
        checkStatus: "queued",
      }]);
    const submitLocalPullRequest = vi.fn(gateway().submitLocalPullRequest);

    const result = await submitSessionLocalPr({
      revisor: gateway({ listLocalPullRequests, submitLocalPullRequest }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);

    expect(result).toMatchObject({ submitted: false, reason: "error" });
    expect(listLocalPullRequests).toHaveBeenCalledTimes(1);
    expect(submitLocalPullRequest).not.toHaveBeenCalled();
  });

  // CC-RV-OPEN-LIST-01: 二重提出の照合は提出先リポジトリの open PR だけを読む。
  it("asks Revisor only for the target repository's open PRs", async () => {
    const listLocalPullRequests = vi.fn(gateway().listLocalPullRequests);
    await submitSessionLocalPr({
      revisor: gateway({ listLocalPullRequests }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(listLocalPullRequests).toHaveBeenCalledWith({ repository: "LUDIARS/Concordia" });
  });

  it("reads no PR listing when the repository is not registered", async () => {
    const listLocalPullRequests = vi.fn(gateway().listLocalPullRequests);
    const result = await submitSessionLocalPr({
      revisor: gateway({ listRepositories: async () => [], listLocalPullRequests }),
      listBranchCommits: async () => ["feat: x"],
      loadSessionTaskPrContent: async () => PR_CONTENT,
      log,
    }, request);
    expect(result).toMatchObject({ submitted: false, reason: "repository_not_registered" });
    expect(listLocalPullRequests).not.toHaveBeenCalled();
  });
});
