import { describe, expect, it } from "vitest";
import { CONSULT_RESUME_NOT_SUPPORTED, planBudgetResumeLaunch } from "./budget-resume-launch.js";

const CONVERSATION = "9914dcf2-7e21-4fcd-96ae-7dfe7c64d662";

describe("planBudgetResumeLaunch", () => {
  it("同じ cwd・テンプレート・部署・チーム・依頼者とモデルで claude --resume を起動する", () => {
    const plan = planBudgetResumeLaunch({
      session: {
        id: "lictor-1",
        provider: "claude-code",
        team_id: "team_a",
        department_id: "dept_a",
        metadata: JSON.stringify({
          model: "claude-opus-5-5", effort: "medium", delegation_call_name: "opus-5-5-movable",
          discord_requester_user_id: "111111111", discord_source_channel_id: "555555555", subsidiary_id: "sub_a",
        }),
      },
      conversationId: CONVERSATION,
      cwd: "E:/Document/Ars",
      consultDepartment: false,
    });
    expect(plan).toMatchObject({
      ok: true,
      spawn: {
        provider: "claude",
        cwd: "E:/Document/Ars",
        args: ["--resume", CONVERSATION, "--model", "claude-opus-5-5", "--effort", "medium"],
        env: { CONCORDIA_TEAM_ID: "team_a" },
      },
      pending: {
        callName: "opus-5-5-movable", departmentId: "dept_a", teamId: "team_a",
        requesterDiscordUserId: "111111111", sourceDiscordChannelId: "555555555", subsidiaryId: "sub_a",
      },
    });
  });

  it("相談部署のセッションは CLI で再開しない (個人のログインへ落とさない)", () => {
    expect(planBudgetResumeLaunch({
      session: { id: "lictor-2", provider: "claude-code", metadata: JSON.stringify({ discord_requester_user_id: "111111111" }) },
      conversationId: CONVERSATION,
      cwd: "E:/consult/engineer",
      consultDepartment: true,
    })).toEqual({ ok: false, error: CONSULT_RESUME_NOT_SUPPORTED });
  });

  it("claude 以外のセッションは再開しない", () => {
    expect(planBudgetResumeLaunch({
      session: { id: "x", provider: "codex-cli", metadata: null }, conversationId: CONVERSATION, cwd: "E:/", consultDepartment: false,
    })).toEqual({ ok: false, error: "resume_requires_claude" });
  });
});
