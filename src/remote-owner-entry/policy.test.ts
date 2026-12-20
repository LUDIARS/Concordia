import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import type { LaunchProposal } from "../launch-proposals/proposal-domain.js";
import type { SessionRow } from "../shared/types.js";
import {
  OWNER_ENTRY_REMOTE_MCP,
  REMOTE_OWNER_ENTRY_INSTRUCTION_RECEIPT_ENDPOINT,
  evaluateRemoteCallerAccess,
  parseRemoteInstructionInput,
  projectRemoteProposalProgress,
  summarizeProposalStates,
} from "./policy.js";

function makeRuntimeToken(prefix: string): string {
  return [prefix, "test", randomBytes(16).toString("hex")].join("-");
}

function makeProposal(overrides: Partial<LaunchProposal> = {}): LaunchProposal {
  return {
    id: "lp_test_001",
    kind: "owner-task",
    source_key: "remote-owner-entry:instruction:req-1",
    project: "Cc",
    title: "リモート指示テスト",
    body: "実装を進める",
    task_reference: null,
    preferred_target: "hq-pc",
    origin_ref: "remote-owner-entry:req-1",
    issuer: "dots",
    state: "launched",
    selected_stages: ["design", "implement", "refute"],
    selected_commander: "claude",
    selected_target: "hq-pc",
    run_note: null,
    ticket_id: "ot_test_0001",
    launched_session_id: "sess-remote-1",
    launch_error: null,
    dismiss_reason: null,
    target_site_id: null,
    site_proposal_id: null,
    hq_proposal_id: null,
    created_at: 1_700_000_000_000,
    updated_at: 1_700_000_000_500,
    expires_at: 1_700_604_800_000,
    ...overrides,
  };
}

function makeSession(overrides: Partial<SessionRow> = {}): SessionRow {
  return {
    id: "sess-remote-1",
    provider: "claude-code",
    repo_path: "E:/Document/Ars/Concordia",
    repo_origin: "LUDIARS/Concordia",
    target_project: "Cc",
    branch: "feat/remote-mcp-entry",
    host: "hq-pc",
    started_at: 1_700_000_001,
    ended_at: null,
    status: "active",
    last_seen_at: 1_700_000_100,
    current_task: "段 9 の実装",
    transcript_path: null,
    ws_clients: 0,
    metadata: JSON.stringify({
      launch_origin: "self",
      owner_entry: OWNER_ENTRY_REMOTE_MCP,
      owner_ticket_id: "ot_test_0001",
      launch_proposal_id: "lp_test_001",
      desktop_plan: {
        phase: "working",
        steps: [
          { content: "設計確認", status: "completed" },
          { content: "テスト作成", status: "in_progress" },
        ],
        summary: null,
        updated_at: 1_700_000_090,
      },
    }),
    ...overrides,
  };
}

describe("remote-owner-entry policy (C-2502〜C-2504)", () => {
  it("C-2502: loopback 直接接続とトークン一致だけを許可し、欠落・不一致・未設定・非直接接続を断る", () => {
    const configured = makeRuntimeToken("remote-caller");
    const wrong = makeRuntimeToken("wrong-caller");

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: configured,
      configuredToken: configured,
    })).toEqual({ ok: true });

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: ` ${configured} `,
      configuredToken: configured,
    })).toEqual({ ok: true });

    expect(evaluateRemoteCallerAccess({
      directLoopback: false,
      presentedToken: configured,
      configuredToken: configured,
    })).toEqual({ ok: false, status: 403, error: "loopback_required" });

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: configured,
      configuredToken: null,
    })).toEqual({ ok: false, status: 403, error: "remote_caller_token_not_configured" });

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: undefined,
      configuredToken: configured,
    })).toEqual({ ok: false, status: 401, error: "remote_caller_token_required" });

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: "   ",
      configuredToken: configured,
    })).toEqual({ ok: false, status: 401, error: "remote_caller_token_required" });

    expect(evaluateRemoteCallerAccess({
      directLoopback: true,
      presentedToken: wrong,
      configuredToken: configured,
    })).toEqual({ ok: false, status: 403, error: "remote_caller_token_mismatch" });
  });

  it("C-2503: 指示入力を正規化し、省略時の既定値と request_id 由来の sourceKey を決定的に組み立てる", () => {
    const minimal = parseRemoteInstructionInput({
      request_id: "req-remote-001",
      project: "Cc",
      text: "1行目の見出し\n詳細本文",
    });
    expect(minimal).toEqual({
      ok: true,
      value: {
        requestId: "req-remote-001",
        sourceKey: "remote-owner-entry:instruction:req-remote-001",
        project: "Cc",
        title: "1行目の見出し",
        text: "1行目の見出し\n詳細本文",
        taskReference: null,
        stages: ["design", "implement", "refute"],
        commander: "claude",
        target: "hq-pc",
        note: null,
        issuer: null,
        issuedBy: "owner",
      },
    });

    const full = parseRemoteInstructionInput({
      request_id: "req-remote-002",
      project: "Cc",
      title: "明示タイトル",
      text: "反証まで含めて進める",
      task_reference: "actio:00000000-0000-4000-8000-000000000001",
      stages: ["refute", "implement"],
      commander: "neon",
      target: "hq-pc",
      note: "既存の API と揃える",
      issuer: "dots",
    });
    expect(full).toEqual({
      ok: true,
      value: {
        requestId: "req-remote-002",
        sourceKey: "remote-owner-entry:instruction:req-remote-002",
        project: "Cc",
        title: "明示タイトル",
        text: "反証まで含めて進める",
        taskReference: "actio:00000000-0000-4000-8000-000000000001",
        stages: ["implement", "refute"],
        commander: "neon",
        target: "hq-pc",
        note: "既存の API と揃える",
        issuer: "dots",
        issuedBy: "owner:dots",
      },
    });

    expect(parseRemoteInstructionInput({ project: "Cc", text: "missing req id" }).ok).toBe(false);
    expect(parseRemoteInstructionInput({ request_id: "r1", project: "Cc", text: "x", stages: [] }).ok).toBe(false);
    expect(parseRemoteInstructionInput({ request_id: "r1", project: "Cc", text: "x", stages: ["unknown"] }).ok).toBe(false);
    expect(parseRemoteInstructionInput({ request_id: "r1", project: "Cc", text: "x", commander: "codex" }).ok).toBe(false);
    expect(parseRemoteInstructionInput({ request_id: "r1", project: "Cc", text: "x", target: "cloud" }).ok).toBe(false);
    expect(parseRemoteInstructionInput({ request_id: "r1\nbad", project: "Cc", text: "x" }).ok).toBe(false);
    expect(REMOTE_OWNER_ENTRY_INSTRUCTION_RECEIPT_ENDPOINT).toBe("remote-owner-entry:instructions");
  });

  it("C-2504: 提案と起動セッションの進捗・プランを読み取り専用ビューへ投影し、未起動時は session=null", () => {
    const proposal = makeProposal();
    const session = makeSession();
    const withSession = projectRemoteProposalProgress(proposal, session);
    expect(withSession.proposal.id).toBe("lp_test_001");
    expect(withSession.session).toMatchObject({
      session_id: "sess-remote-1",
      status: "active",
      provider: "claude-code",
      branch: "feat/remote-mcp-entry",
      current_task: "段 9 の実装",
      launch_origin: "self",
      owner_entry: OWNER_ENTRY_REMOTE_MCP,
      owner_ticket_id: "ot_test_0001",
      launch_proposal_id: "lp_test_001",
      progress_status: {
        kind: "progress_status",
        plan: {
          phase: "working",
          steps: [
            { content: "設計確認", status: "completed" },
            { content: "テスト作成", status: "in_progress" },
          ],
        },
      },
    });

    const withoutSession = projectRemoteProposalProgress(
      makeProposal({ id: "lp_pending", state: "pending", launched_session_id: null }),
      null,
    );
    expect(withoutSession.proposal.id).toBe("lp_pending");
    expect(withoutSession.session).toBeNull();

    expect(summarizeProposalStates([
      makeProposal({ state: "pending" }),
      makeProposal({ state: "launched" }),
      makeProposal({ state: "launched" }),
      makeProposal({ state: "launch_failed" }),
    ])).toEqual({
      total: 4,
      pending: 1,
      site_pending: 0,
      approved: 0,
      launched: 2,
      launch_failed: 1,
      dismissed: 0,
      expired: 0,
    });
  });
});
