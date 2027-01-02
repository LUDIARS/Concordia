/**
 * 委託子承認 API (項目9): 子の承認要求は親一次受けで、決められるのは親だけ。
 * spec/feature/delegation-coordination.md §5。
 */
import { describe, it, expect, beforeEach } from "vitest";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { makeDiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import { delegationRouter } from "./delegation.js";
import type { DelegationService } from "../delegation/service.js";

let app: Hono;

const post = (path: string, body: unknown) =>
  app.request(path, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
// eslint-disable-next-line @typescript-eslint/no-explicit-any
const readJson = async (res: Response): Promise<Record<string, any>> => (await res.json()) as Record<string, any>;

beforeEach(async () => {
  const db = makeTestDb();
  const repo = new DelegationRepo(testDbPort(db));
  const sessions = new SessionsRepo(testDbPort(db));
  const approvalQuestions = makeDiscordPendingQuestionsRepo(testDbPort(db));
  for (const id of ["parent", "child"]) {
    await sessions.insertSession({
      id, provider: "claude-code", repo_path: "/tmp/repo", repo_origin: null, branch: null,
      host: "test-host", started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null,
    });
  }
  await repo.createRun({
    id: "run1", template_id: null, call_name: "impl", target_provider: "claude",
    parent_session_id: "parent", child_session_id: "child", args: {},
    rendered_prompt: "prompt", prompt_file_path: "/tmp/prompt.md", spawn_pid: 123,
    spawn_command: ["lictor", "claude"], triggered_by: null, status: "spawned",
  });
  app = new Hono();
  app.route("/v1/delegation", delegationRouter({
    repo, service: {} as DelegationService, sessions, approvalQuestions,
  }));
});

describe("/v1/delegation/runs/:id/approval", () => {
  it("creates a parent-first approval and dedupes by request_id", async () => {
    const created = await post("/v1/delegation/runs/run1/approval", {
      question: "本番へ push してよいか", request_id: "req-1",
    });
    expect(created.status).toBe(201);
    const body = await readJson(created);
    expect(body.status).toBe("pending_parent");

    const resent = await post("/v1/delegation/runs/run1/approval", {
      question: "本番へ push してよいか", request_id: "req-1",
    });
    expect(resent.status).toBe(200);
    expect(await readJson(resent)).toMatchObject({ approval_id: body.approval_id, duplicate: true });

    const conflict = await post("/v1/delegation/runs/run1/approval", {
      question: "別の内容", request_id: "req-1",
    });
    expect(conflict.status).toBe(409);
  });

  it("only the parent can decide; the child cannot approve itself", async () => {
    const { approval_id } = await readJson(await post("/v1/delegation/runs/run1/approval", { question: "よいか" }));
    const byChild = await post(`/v1/delegation/runs/run1/approval/${approval_id}/decision`, {
      parent_session_id: "child", decision: "approve",
    });
    expect(byChild.status).toBe(403);

    const byParent = await post(`/v1/delegation/runs/run1/approval/${approval_id}/decision`, {
      parent_session_id: "parent", decision: "approve", note: "範囲内",
    });
    expect(byParent.status).toBe(200);
    expect(await readJson(byParent)).toMatchObject({ status: "approved" });

    const again = await post(`/v1/delegation/runs/run1/approval/${approval_id}/decision`, {
      parent_session_id: "parent", decision: "reject",
    });
    expect(again.status).toBe(409);
    expect(await readJson(again)).toMatchObject({ status: "approved" });

    const view = await readJson(await app.request(`/v1/delegation/runs/run1/approval/${approval_id}`));
    expect(view).toMatchObject({ status: "approved", answer_text: "承認: 範囲内" });
  });

  it("escalates to a human and reports that state distinctly", async () => {
    const { approval_id } = await readJson(await post("/v1/delegation/runs/run1/approval", { question: "裁けない" }));
    const escalated = await post(`/v1/delegation/runs/run1/approval/${approval_id}/decision`, {
      parent_session_id: "parent", decision: "escalate", note: "判断材料不足",
    });
    expect(escalated.status).toBe(200);
    expect(await readJson(escalated)).toMatchObject({ status: "escalated_to_human" });
    const view = await readJson(await app.request(`/v1/delegation/runs/run1/approval/${approval_id}`));
    expect(view.status).toBe("escalated_to_human");
    expect(view.escalated_at).not.toBeNull();
  });

  it("hides approvals of other runs and unknown runs", async () => {
    const { approval_id } = await readJson(await post("/v1/delegation/runs/run1/approval", { question: "よいか" }));
    expect((await app.request(`/v1/delegation/runs/other/approval/${approval_id}`)).status).toBe(404);
    expect((await post("/v1/delegation/runs/nope/approval", { question: "よいか" })).status).toBe(404);
  });
});
