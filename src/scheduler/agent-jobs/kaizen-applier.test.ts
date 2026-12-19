import { describe, expect, it, vi } from "vitest";
import type { InstructionRecord } from "../../agent-instructions/instruction-service.js";
import { applyKaizenResult, planKaizenApplications, type KaizenJudgment, type KaizenLaunchProposalInput } from "./kaizen-applier.js";
import { assessKaizenProposal } from "./kaizen-proposal.js";
import { kaizenCloudLimit } from "./kaizen-settings.js";

const fix = { kind: "cloud_fix", title: "集計の改善", reason: "失敗が3件", target_repo: "Cc", instruction: "集計から重複を除く" };
const judgment = { ...fix, kind: "human_judgment" };

function record(items: unknown[], overrides: Partial<InstructionRecord> = {}): InstructionRecord {
  return {
    id: "inst:dots:20261124T000000Z:000001",
    agent: "dots",
    type: "run_task",
    title: "カイゼン",
    createdAt: "",
    ackedAt: null,
    finishedAt: "",
    status: "done",
    body: "",
    params: {},
    resultSummary: "要約 @everyone",
    resultDetail: { proposals: items, items: ["所見 https://example.com @here"] },
    ...overrides,
  };
}

function setup() {
  const proposed: KaizenLaunchProposalInput[] = [];
  let seq = 0;
  const propose = vi.fn(async (input: KaizenLaunchProposalInput) => {
    proposed.push(input);
    return { proposal: { id: `lp_${++seq}`, state: "pending" }, created: true };
  });
  const syncCards = vi.fn(async () => {});
  const target = vi.fn(async (repo: string) => (repo === "/cc" ? { repositoryKey: "/cc", targetId: "cc" } : null));
  const card = vi.fn((_input: KaizenJudgment) => {});
  const submit = vi.fn(async () => ({ state: "submitted", taskReference: "actio:one" }));
  return {
    proposed,
    propose,
    syncCards,
    target,
    card,
    submit,
    limit: () => 1,
    projects: () => new Map([["Cc", "/cc"], ["Li", "/li"]]),
  };
}

describe("daily kaizen proposal application (段 4: launch_proposals への登録)", () => {
  it("受け入れ条件 1: kaizen-daily の cloud_fix は自動投入せず kaizen-fix 提案として登録し、human_judgment は判断カードにする", async () => {
    const ports = setup();
    const report = await applyKaizenResult(
      record([{ ...fix, target_repo: "Li", title: "Li の修正" }, fix, judgment]),
      ports,
      () => true,
      "kaizen-daily",
    );

    // mayLaunch=true でもクラウド投入・ターゲット照合は一切起きない
    expect(ports.target).not.toHaveBeenCalled();
    expect(ports.submit).not.toHaveBeenCalled();

    // 2 件の cloud_fix は kaizen-fix 提案として指示本文ごと登録される
    expect(ports.propose).toHaveBeenCalledTimes(2);
    expect(ports.proposed).toEqual([
      {
        kind: "kaizen-fix",
        sourceKey: expect.stringMatching(/^kaizen-[a-f0-9]{64}-1$/),
        project: "Li",
        title: "Li の修正",
        body: fix.instruction,
        originRef: "inst:dots:20261124T000000Z:000001",
        issuer: "dots",
      },
      {
        kind: "kaizen-fix",
        sourceKey: expect.stringMatching(/^kaizen-[a-f0-9]{64}-2$/),
        project: "Cc",
        title: fix.title,
        body: fix.instruction,
        originRef: "inst:dots:20261124T000000Z:000001",
        issuer: "dots",
      },
    ]);
    expect(ports.syncCards).toHaveBeenCalledOnce();

    // human_judgment は従来どおり判断カードになる
    expect(ports.card).toHaveBeenCalledOnce();
    expect(ports.card.mock.calls[0]?.[0].summary).toContain("人間の判断が必要");

    expect(report).toContain("実装提案 2 件・判断カード 1 件・登録失敗 0 件・不正または件数超過 0 件");
    expect(report).not.toMatch(/@everyone|@here|https:\/\/example.com/);
  });

  it("受け入れ条件 1: deps-sweep-daily でも自動投入せず重複を除いて kaizen-fix 提案を登録し、mayLaunch=false でも提案する", async () => {
    const ports = setup();
    const depFix = {
      kind: "cloud_fix",
      title: "example を更新",
      reason: "修正版 1.2.4 が必要",
      target_repo: "Cc",
      instruction: "example を 1.2.3 から 1.2.4 に更新し lockfile を更新する",
    };
    const depRecord = record(
      [depFix, depFix, { ...depFix, target_repo: "Li" }],
      {
        id: "inst:grok:20261124T000000Z:000002",
        agent: "grok",
        params: { data: { repos: [{ code: "Cc" }] } },
      },
    );

    const plan = planKaizenApplications(depRecord, new Set(["Cc"]), "deps-sweep-daily");
    expect(plan.proposals).toHaveLength(1);
    expect(plan.rejected).toBe(1);

    const report = await applyKaizenResult(depRecord, ports, () => false, "deps-sweep-daily");
    expect(ports.target).not.toHaveBeenCalled();
    expect(ports.submit).not.toHaveBeenCalled();
    expect(ports.propose).toHaveBeenCalledOnce();
    expect(ports.proposed[0]).toMatchObject({
      kind: "kaizen-fix",
      project: "Cc",
      title: depFix.title,
      body: depFix.instruction,
      originRef: "inst:grok:20261124T000000Z:000002",
      issuer: "grok",
    });
    expect(ports.syncCards).toHaveBeenCalledOnce();
    expect(report).toContain("日次依存関係点検");
    expect(report).toContain("実装提案 1 件・判断カード 0 件・登録失敗 0 件・不正または件数超過 1 件");
  });

  it("rejects unregistered repositories and instructions beyond the limit", async () => {
    const ports = setup();
    const report = await applyKaizenResult(
      record([{ ...fix, target_repo: "../Cc" }, { ...fix, instruction: "あ".repeat(3001) }]),
      ports,
      () => true,
    );
    expect(ports.propose).not.toHaveBeenCalled();
    expect(ports.syncCards).not.toHaveBeenCalled();
    expect(ports.target).not.toHaveBeenCalled();
    expect(ports.submit).not.toHaveBeenCalled();
    expect(ports.card).not.toHaveBeenCalled();
    expect(report).toContain("不正または件数超過 2 件");
    expect(assessKaizenProposal({ ...fix, instruction: "あ".repeat(3000) }, new Set(["Cc"])).kind).toBe("cloud_fix");
    expect(kaizenCloudLimit(null)).toBe(3);
    expect(kaizenCloudLimit("4")).toBe(4);
  });

  it("提案登録に失敗してもクラウド投入へ落とさず、秘密を漏らさずに判断カードへ残す (CC-UL-INV-10)", async () => {
    const ports = setup();
    const secretDetail = ["private", "token", "value"].join(" ");
    ports.propose.mockRejectedValueOnce(new Error(secretDetail));
    const report = await applyKaizenResult(record([fix]), ports, () => true);
    expect(ports.target).not.toHaveBeenCalled();
    expect(ports.submit).not.toHaveBeenCalled();
    expect(ports.card).toHaveBeenCalledOnce();
    expect(ports.card.mock.calls[0]?.[0].summary).toContain("提案を登録できません");
    expect(report).toContain("実装提案 0 件・判断カード 1 件・登録失敗 1 件");
    expect(report).not.toContain(secretDetail);
  });
});
