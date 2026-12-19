import { describe, expect, it } from "vitest";
import {
  DEFAULT_LAUNCH_STAGES,
  DEFAULT_PROPOSAL_EXPIRE_DAYS,
  InvalidLaunchProposalInputError,
  cardSourceKindForProposalKind,
  classifyLaunchOutcome,
  decideProposalRunTransition,
  issuedViaForProposalKind,
  normalizeCreateProposalInput,
  normalizeExpireDays,
  normalizeRunInput,
  validateCommander,
  validateStages,
  validateTarget,
} from "./proposal-domain.js";

describe("launch-proposals domain validation (CC-UL-INV-15)", () => {
  it("受け入れ条件 1: 工程 0 個・配列以外・未知の工程名を拒否し、有効な工程を正規順で返す", () => {
    expect(() => validateStages([])).toThrow(InvalidLaunchProposalInputError);
    expect(() => validateStages(["unknown"])).toThrow(InvalidLaunchProposalInputError);
    expect(() => validateStages(["design", "deploy"])).toThrow(InvalidLaunchProposalInputError);
    expect(() => validateStages("design")).toThrow(InvalidLaunchProposalInputError);
    expect(() => validateStages(null)).toThrow(InvalidLaunchProposalInputError);

    expect(validateStages(["refute", "design", "refute"])).toEqual(["design", "refute"]);
    expect(validateStages(["implement"])).toEqual(["implement"]);
    expect(validateStages(["refute", "implement", "design"])).toEqual(DEFAULT_LAUNCH_STAGES);
  });

  it("司令塔と実行先を検証し、未指定の実行先は hq-pc に正規化する", () => {
    expect(validateCommander("claude")).toBe("claude");
    expect(validateCommander("neon")).toBe("neon");
    expect(() => validateCommander("codex")).toThrow(InvalidLaunchProposalInputError);
    expect(() => validateCommander("")).toThrow(InvalidLaunchProposalInputError);

    expect(validateTarget(undefined)).toBe("hq-pc");
    expect(validateTarget(null)).toBe("hq-pc");
    expect(validateTarget("hq-pc")).toBe("hq-pc");
    expect(() => validateTarget("codex-cloud")).toThrow(InvalidLaunchProposalInputError);
  });

  it("normalizeRunInput は stages 省略時に既定 3 工程を使い、空配列や未知工程名は拒否する", () => {
    expect(normalizeRunInput({ commander: "claude" })).toMatchObject({
      stages: ["design", "implement", "refute"],
      commander: "claude",
      target: "hq-pc",
      note: null,
      requestId: null,
    });
    expect(() => normalizeRunInput({ stages: [], commander: "claude" })).toThrow(InvalidLaunchProposalInputError);
    expect(() => normalizeRunInput({ stages: ["bogus"], commander: "neon" })).toThrow(InvalidLaunchProposalInputError);
  });

  it("提案の種類ごとに本人の券の入口種別と管制カード出所種別を決める", () => {
    expect(issuedViaForProposalKind("owner-task")).toBe("web-instruction");
    expect(issuedViaForProposalKind("kaizen-fix")).toBe("card-approval");
    expect(issuedViaForProposalKind("agent-request")).toBe("card-approval");

    expect(cardSourceKindForProposalKind("owner-task")).toBe("owner-task");
    expect(cardSourceKindForProposalKind("kaizen-fix")).toBe("kaizen-proposal");
    expect(cardSourceKindForProposalKind("agent-request")).toBe("agent-proposal");
  });

  it("実行時の状態遷移と起動結果分類を決定的に判定する", () => {
    expect(decideProposalRunTransition({ state: "pending" })).toEqual({ action: "approve_and_launch" });
    expect(decideProposalRunTransition({ state: "launch_failed" })).toEqual({ action: "approve_and_launch" });
    expect(decideProposalRunTransition({ state: "approved" })).toEqual({ action: "replay" });
    expect(decideProposalRunTransition({ state: "launched" })).toEqual({ action: "replay" });
    expect(decideProposalRunTransition({ state: "dismissed" })).toEqual({ action: "conflict", state: "dismissed" });
    expect(decideProposalRunTransition({ state: "expired" })).toEqual({ action: "conflict", state: "expired" });

    expect(classifyLaunchOutcome({ ok: true })).toEqual({ nextState: "launched", error: null });
    expect(classifyLaunchOutcome({ ok: false, error: "spawn failed" })).toEqual({
      nextState: "launch_failed",
      error: "spawn failed",
    });
    expect(classifyLaunchOutcome({ ok: false, error: "  " })).toEqual({
      nextState: "launch_failed",
      error: "commander launch failed",
    });
  });

  it("有効期限日数の既定値・範囲外フォールバックと提案作成入力の正規化", () => {
    expect(normalizeExpireDays(undefined)).toBe(DEFAULT_PROPOSAL_EXPIRE_DAYS);
    expect(normalizeExpireDays("14")).toBe(14);
    expect(normalizeExpireDays("0")).toBe(DEFAULT_PROPOSAL_EXPIRE_DAYS);
    expect(normalizeExpireDays("999")).toBe(DEFAULT_PROPOSAL_EXPIRE_DAYS);

    const created = normalizeCreateProposalInput(
      {
        kind: "owner-task",
        sourceKey: "task-1",
        title: " 実装カード ",
        body: " 詳細本文 ",
        project: "Concordia",
      },
      1_000_000,
      7,
    );
    expect(created.title).toBe("実装カード");
    expect(created.body).toBe("詳細本文");
    expect(created.expiresAt).toBe(1_000_000 + 7 * 24 * 60 * 60 * 1000);
  });
});
