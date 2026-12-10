import Database from "better-sqlite3";
import { describe, expect, it, vi } from "vitest";
import * as workActions from "../taskflow/project-work-dispatch.js";
import { applyMigrations } from "../db/schema.js";
import { makeGithubIssueRunsRepo } from "../db/github-issue-runs-repo.js";
import { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { GithubWorkflowConfig } from "../github/config.js";
import type { GithubGateway } from "../github/gh-cli.js";
import { githubSignature } from "../github/signature.js";
import { githubRouter } from "./github.js";
import { testDbPort } from "../../tests/helpers/db.js";

const SECRET = "webhook-secret-value";
/** リポジトリ別 secret のテスト値 (実物ではない。 流出検査に引っかからない語形で置く)。 */
const REPO_SECRET = "repo-webhook-secret-value";
const OTHER_REPO_SECRET = "other-repo-webhook-secret-value";

function payload(): Record<string, unknown> {
  return {
    action: "labeled",
    label: { name: "Cc" },
    sender: { login: "neco" },
    repository: { full_name: "LUDIARS/Concordia" },
    issue: {
      number: 42,
      title: "落ちる",
      body: "手順",
      html_url: "https://github.com/LUDIARS/Concordia/issues/42",
      labels: [{ name: "Cc" }],
      user: { login: "neco" },
    },
  };
}

function config(secret: string | null, repoSecrets: Record<string, string> = {}): GithubWorkflowConfig {
  const forRepo = (repoOrigin: string): string | null => repoSecrets[repoOrigin.toLowerCase()] ?? null;
  return {
    label: () => "Cc",
    trustedActors: () => ["neco"],
    pollIntervalMs: () => 300_000,
    baseBranch: () => "main",
    fixCallName: () => "github-issue-fix",
    webhookSecret: () => secret,
    setWebhookSecret: async () => {},
    clearWebhookSecret: async () => {},
    repoWebhookSecret: forRepo,
    setRepoWebhookSecret: async () => {},
    clearRepoWebhookSecret: async () => {},
    hasRepoWebhookSecret: (repoOrigin: string) => forRepo(repoOrigin) !== null,
  };
}

function github(): GithubGateway {
  return {
    listLabeledIssues: async () => [],
    findLabelActor: async () => null,
    commentOnIssue: async () => {},
    createPullRequest: async () => "https://github.com/LUDIARS/Concordia/pull/1",
    findPullRequestByHead: async () => null,
  };
}

async function harness(options: {
  secret?: string | null;
  enabled?: boolean;
  /** リポジトリ別 secret (owner/name は小文字で渡す)。 */
  repoSecrets?: Record<string, string>;
  /** 署名済みの pull_request を受け取る口 (GLab-UnityHub の仕様下書き)。 */
  onPullRequest?: (repo: string, payload: unknown) => void;
} = {}) {
  const db = new Database(":memory:");
  applyMigrations(db);
  const projects = new ProjectCodesRepo(testDbPort(db));
  await projects.register({
    code: "Cc",
    project: "Concordia",
    repoPath: "E:/Document/Ars/Concordia",
    repoOrigin: "https://github.com/LUDIARS/Concordia.git",
    addedBy: "test",
  });
  await projects.setGithubIssueWorkflow("Cc", true);
  const runs = makeGithubIssueRunsRepo(testDbPort(db));
  const delivered = new Set<string>();
  let invoked = 0;
  const workflowConfig = config(
    options.secret === undefined ? SECRET : options.secret,
    options.repoSecrets ?? {},
  );
  const app = githubRouter({
    runs,
    config: workflowConfig,
    markDelivery: (id) => (delivered.has(id) ? false : (delivered.add(id), true)),
    pollOnce: async () => ({ scanned: 0, dispatched: 0 }),
    isEnabled: () => options.enabled ?? true,
    ...(options.onPullRequest ? { onPullRequest: options.onPullRequest } : {}),
    dispatch: {
      runs,
      projects,
      config: workflowConfig,
      github: github(),
      invoke: async () => ({
        ok: (invoked += 1) > 0,
        run: { id: "deleg-1" },
        rendered_prompt: "",
        prompt_file_path: "",
      } as never),
    },
  });
  return { db, app, runs, invoked: () => invoked };
}

/** 承認まわりのテストが直接 run を作るための入力 (webhook を通さない分)。 */
function runInput() {
  return {
    repoOrigin: "LUDIARS/Concordia",
    issueNumber: 42,
    issueTitle: "落ちる",
    issueUrl: "https://github.com/LUDIARS/Concordia/issues/42",
    label: "Cc",
    actor: "drive-by",
    issueAuthor: "drive-by",
    projectCode: "Cc",
    repoPath: "E:/Document/Ars/Concordia",
    branch: "cc-issue-42",
  };
}

async function post(app: Awaited<ReturnType<typeof harness>>["app"], body: string, headers: Record<string, string>) {
  return app.request("/webhook", { method: "POST", body, headers });
}

describe("POST /v1/github/webhook", () => {
  it("dispatches a same-repository signed merge and ignores a fork with the same branch name", async () => {
    const repository = { full_name: "LUDIARS/Concordia" };
    const { app, db } = await harness({ repoSecrets: { "ludiars/concordia": REPO_SECRET } });
    const merge = vi.spyOn(workActions, "dispatchWorkMerge").mockResolvedValue();
    try {
      for (const full_name of ["fork/Concordia", repository.full_name]) {
        const body = JSON.stringify({ repository, action: "closed", pull_request: { merged: true,
          base: { repo: repository, ref: "main" }, head: { repo: { full_name }, ref: "cc-task-42" } } });
        await post(app, body, { "x-github-event": "pull_request", "x-github-delivery": full_name,
          "x-hub-signature-256": githubSignature(REPO_SECRET, body) });
      }
      expect(merge.mock.calls).toEqual([["LUDIARS/Concordia", "main", "cc-task-42"]]);
    } finally { merge.mockRestore(); db.close(); }
  });
  it("repo 個別 secret で署名を通った pull_request を onPullRequest へ渡す (GLab-UnityHub の PR フック)", async () => {
    const repository = { full_name: "LUDIARS/Concordia" };
    const onPullRequest = vi.fn();
    const { app, db } = await harness({ repoSecrets: { "ludiars/concordia": REPO_SECRET }, onPullRequest });
    try {
      const body = JSON.stringify({ repository, action: "opened", pull_request: { number: 7, head: { sha: "abc1234" } } });
      await post(app, body, { "x-github-event": "pull_request", "x-github-delivery": "pr-1", "x-hub-signature-256": githubSignature(REPO_SECRET, body) });
      expect(onPullRequest).toHaveBeenCalledWith("LUDIARS/Concordia", expect.objectContaining({ action: "opened" }));
      // 署名が違えば渡さない。
      await post(app, body, { "x-github-event": "pull_request", "x-github-delivery": "pr-2", "x-hub-signature-256": githubSignature(OTHER_REPO_SECRET, body) });
      expect(onPullRequest).toHaveBeenCalledTimes(1);
    } finally { db.close(); }
  });

  it("dispatches a correctly signed issues event", async () => {
    const { db, app, runs } = await harness();
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-1",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(202);
    expect(await runs.findByIssue("LUDIARS/Concordia", 42, "Cc")).not.toBeNull();
    db.close();
  });

  it("リポジトリ別 secret があればそれで検証する", async () => {
    const { db, app, runs } = await harness({
      secret: SECRET,
      repoSecrets: { "ludiars/concordia": REPO_SECRET },
    });
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-repo",
      "x-hub-signature-256": githubSignature(REPO_SECRET, body),
    });
    expect(response.status).toBe(202);
    expect(await runs.findByIssue("LUDIARS/Concordia", 42, "Cc")).not.toBeNull();
    db.close();
  });

  it("リポジトリ別 secret があるリポには共通 secret の署名を通さない", async () => {
    // 共通 secret 1 本だと、 別リポの webhook 設定を知る相手がこのリポになりすませた。
    // 専用 secret を入れた時点で、 その経路は署名で閉じる (2026-09-06 neco 指摘)。
    const { db, app, runs } = await harness({
      secret: SECRET,
      repoSecrets: { "ludiars/concordia": REPO_SECRET },
    });
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-spoof",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(401);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("別リポの secret で署名したなりすましを拒否する", async () => {
    const { db, app, runs } = await harness({
      secret: null,
      repoSecrets: {
        "ludiars/concordia": REPO_SECRET,
        "melpot/other": OTHER_REPO_SECRET,
      },
    });
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-cross",
      // 別プロジェクトの secret を持っている相手が LUDIARS/Concordia を名乗った場合。
      "x-hub-signature-256": githubSignature(OTHER_REPO_SECRET, body),
    });
    expect(response.status).toBe(401);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("rejects an unsigned request", async () => {
    const { db, app, runs } = await harness();
    const body = JSON.stringify(payload());
    const response = await post(app, body, { "x-github-event": "issues", "x-github-delivery": "d-1" });
    expect(response.status).toBe(401);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("rejects a request signed with the wrong secret", async () => {
    const { db, app, runs } = await harness();
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-1",
      "x-hub-signature-256": githubSignature("not-the-secret", body),
    });
    expect(response.status).toBe(401);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("refuses every request while no secret is configured", async () => {
    const { db, app, runs } = await harness({ secret: null });
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-1",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(503);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("does not dispatch a signed event while the workflow is disabled", async () => {
    const { db, app, runs } = await harness({ enabled: false });
    const body = JSON.stringify(payload());
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-disabled",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(409);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("rejects an oversized body before dispatch", async () => {
    const { db, app, runs } = await harness();
    const body = "x".repeat(1024 * 1024 + 1);
    const response = await post(app, body, {
      "content-length": String(Buffer.byteLength(body)),
      "x-github-event": "issues",
      "x-github-delivery": "d-large",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(413);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("answers a ping without touching the workflow", async () => {
    const { db, app, runs } = await harness();
    const body = JSON.stringify({ zen: "…" });
    const response = await post(app, body, {
      "x-github-event": "ping",
      "x-github-delivery": "d-ping",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(response.status).toBe(200);
    expect(await runs.list()).toEqual([]);
    db.close();
  });

  it("ignores a redelivery of the same event", async () => {
    const { db, app } = await harness();
    const body = JSON.stringify(payload());
    const headers = {
      "x-github-event": "issues",
      "x-github-delivery": "d-1",
      "x-hub-signature-256": githubSignature(SECRET, body),
    };
    await post(app, body, headers);
    const again = await post(app, body, headers);
    expect(await again.json()).toEqual({ ok: true, duplicate: true });
    db.close();
  });

  it("ignores events for other labels", async () => {
    const { db, app, runs } = await harness();
    const other = payload();
    other.label = { name: "bug" };
    const body = JSON.stringify(other);
    const response = await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-2",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    expect(await response.json()).toMatchObject({ ignored: "label_absent" });
    expect(await runs.list()).toEqual([]);
    db.close();
  });
});

describe("approval gate", () => {
  it("holds an issue from an unknown labeler and starts it only once approved", async () => {
    const { db, app, runs, invoked } = await harness();
    const untrusted = payload();
    untrusted.sender = { login: "drive-by" };
    (untrusted.issue as Record<string, unknown>).user = { login: "drive-by" };
    const body = JSON.stringify(untrusted);
    await post(app, body, {
      "x-github-event": "issues",
      "x-github-delivery": "d-approval",
      "x-hub-signature-256": githubSignature(SECRET, body),
    });
    const held = (await runs.findByIssue("LUDIARS/Concordia", 42, "Cc"))!;
    expect(held.status).toBe("awaiting_approval");
    expect(invoked()).toBe(0);

    const approved = await app.request(`/issue-runs/${held.id}/approve`, { method: "POST" });
    expect(approved.status).toBe(200);
    expect((await runs.find(held.id))?.status).toBe("running");
    expect(invoked()).toBe(1);
    db.close();
  });

  it("refuses to approve a run that is not waiting for it", async () => {
    const { db, app, runs } = await harness();
    const created = (await runs.create(runInput(), "queued"))!;
    const response = await app.request(`/issue-runs/${created.id}/approve`, { method: "POST" });
    expect(response.status).toBe(409);
    db.close();
  });

  it("rejects with a reason and never starts the delegation", async () => {
    const { db, app, runs, invoked } = await harness();
    const created = (await runs.create(runInput(), "awaiting_approval"))!;
    const response = await app.request(`/issue-runs/${created.id}/reject`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ reason: "仕様の相談なのでコードは触らない" }),
    });
    expect(response.status).toBe(200);
    const stored = (await runs.find(created.id))!;
    expect(stored.status).toBe("skipped");
    expect(stored.detail).toBe("仕様の相談なのでコードは触らない");
    expect(invoked()).toBe(0);
    db.close();
  });

  it("requires a reason to reject (does not close silently)", async () => {
    const { db, app, runs } = await harness();
    const created = (await runs.create(runInput(), "awaiting_approval"))!;
    const response = await app.request(`/issue-runs/${created.id}/reject`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({}),
    });
    expect(response.status).toBe(400);
    expect((await runs.find(created.id))?.status).toBe("awaiting_approval");
    db.close();
  });
});

describe("issue run listing and retry", () => {
  it("rejects unknown run statuses", async () => {
    const { db, app } = await harness();
    const response = await app.request("/issue-runs?status=running,not-a-status");
    expect(response.status).toBe(400);
    db.close();
  });

  it("refuses to retry a run that is still in flight", async () => {
    const { db, app, runs } = await harness();
    const created = (await runs.create({
      repoOrigin: "LUDIARS/Concordia",
      issueNumber: 42,
      issueTitle: "落ちる",
      issueUrl: "https://github.com/LUDIARS/Concordia/issues/42",
      label: "Cc",
      actor: "neco",
      issueAuthor: "neco",
      projectCode: "Cc",
      repoPath: "E:/Document/Ars/Concordia",
      branch: "cc-issue-42",
    }))!;
    await runs.update(created.id, { status: "running" });
    const response = await app.request(`/issue-runs/${created.id}/retry`, { method: "POST" });
    expect(response.status).toBe(409);
    db.close();
  });

  it("clears a terminal run so the poller can pick the issue up again", async () => {
    const { db, app, runs } = await harness();
    const created = (await runs.create({
      repoOrigin: "LUDIARS/Concordia",
      issueNumber: 42,
      issueTitle: "落ちる",
      issueUrl: "https://github.com/LUDIARS/Concordia/issues/42",
      label: "Cc",
      actor: "neco",
      issueAuthor: "neco",
      projectCode: "Cc",
      repoPath: "E:/Document/Ars/Concordia",
      branch: "cc-issue-42",
    }))!;
    await runs.update(created.id, { status: "failed" });
    const response = await app.request(`/issue-runs/${created.id}/retry`, { method: "POST" });
    expect(response.status).toBe(200);
    expect(await runs.find(created.id)).toBeNull();
    db.close();
  });
});
