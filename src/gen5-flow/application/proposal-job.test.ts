import { describe, expect, it, vi } from "vitest";
import type { Gen5CalliopeSkillName } from "../domain/calliope-skills.js";
import type {
  Gen5Calliope, Gen5CalliopeResult, Gen5ConfluxPort, Gen5EnabledProject, Gen5EventInput, Gen5Job, Gen5SpecSyncPort,
} from "./driver-ports.js";
import { GEN5_REFUSED_RETRY_MS, Gen5ProposalJob } from "./proposal-job.js";

const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: null,
  config: { conflux_project: "ICE", praeforma_project: "p-ice", ux_sources: [], actio_assignee: null, replay: null },
};
const ROUTE = {
  action: "route" as const, target_tide: "jump-feel", tide_title: "ジャンプの手応え", title: "着氷の演出", summary: "着氷で振動", ux_rationale: "見守る演出",
};
const ORIGIN = {
  event_key: "di:proposal:1", source: "di", kind: "improvement_proposal", project_code: "ICE", target_key: "game:ice",
  origin: "ai", summary: "着氷が地味", ref_url: null,
};

function job(payload: string | null = null, attempts = 0): Gen5Job {
  return { key: "proposal:x", kind: "proposal", project_code: "ICE", origin_key: ORIGIN.event_key, state: "running", attempts, next_attempt_at: 0, payload, last_error: null };
}

type Outputs = Partial<Record<Gen5CalliopeSkillName, Gen5CalliopeResult<Gen5CalliopeSkillName>>>;

function setup(options: { outputs?: Outputs; tides?: string[]; spec?: Awaited<ReturnType<Gen5SpecSyncPort["sync"]>>; propose?: Awaited<ReturnType<Gen5ConfluxPort["propose"]>> } = {}) {
  const records: Gen5EventInput[] = [];
  const outputs: Outputs = {
    "po-triage": { ok: true, value: ROUTE },
    "tide-close": { ok: true, value: { close_tides: [{ slug: "old-tide", reason: "吸収された" }, { slug: "jump-feel", reason: "矛盾" }] } },
    "tide-open": { ok: true, value: { title: "ジャンプの手応え", concept: "着氷の手応えを探る" } },
    "spec-sync": { ok: true, value: { title: "着氷演出", content: "## 変更の要点\n- 振動", rationale: "見守る演出" } },
    ...options.outputs,
  };
  const calls: string[] = [];
  const calliope: Gen5Calliope = {
    run: vi.fn(async (name: Gen5CalliopeSkillName) => { calls.push(name); return outputs[name]!; }) as Gen5Calliope["run"],
  };
  const conflux = {
    tides: vi.fn(async () => (options.tides ?? []).map((slug) => ({ slug, title: null, state: "open" }))),
    openTide: vi.fn(async () => ({ ok: true as const })),
    propose: vi.fn(async () => options.propose ?? { kind: "created" as const }),
    closeTide: vi.fn(async () => ({ ok: true as const })),
  };
  const specs = { sync: vi.fn(async () => options.spec ?? { ok: true as const, fragmentId: "f1", reconstructionId: "r1", changeCount: 2 }) };
  const proposal = new Gen5ProposalJob({
    ledger: { latestSummary: async () => null, hasEvent: async () => false, findEvent: async (key) => (key === ORIGIN.event_key ? ORIGIN : null) },
    writer: { record: async (input) => { records.push(input); return true; } },
    conflux, calliope, specs,
    uxSources: { read: async () => [] },
  });
  return { proposal, records, conflux, specs, calls };
}

describe("Gen5ProposalJob (CC-GEN5-DRIVE-04/05)", () => {
  it("振り分け → 閉じる → 無い潮流を開く → Praeforma へ同期 → 中継 の順に進み、 振り分け先は閉じない", async () => {
    const t = setup();
    const outcome = await t.proposal.run(job(), PROJECT);
    expect(outcome.kind).toBe("done");
    expect(t.calls).toEqual(["po-triage", "tide-close", "tide-open", "spec-sync"]);
    expect(t.conflux.closeTide).toHaveBeenCalledTimes(1);
    expect(t.conflux.closeTide).toHaveBeenCalledWith("ICE", "old-tide", "吸収された");
    expect(t.conflux.openTide).toHaveBeenCalledWith("ICE", { slug: "jump-feel", title: "ジャンプの手応え", concept: "着氷の手応えを探る" });
    expect(t.specs.sync).toHaveBeenCalledWith("p-ice", expect.objectContaining({ sourceEventId: expect.stringMatching(/^cc-gen5-/) }));
    expect(t.conflux.propose).toHaveBeenCalledWith(expect.objectContaining({
      projectCode: "ICE", targetTide: "jump-feel", title: "着氷の演出",
      evidence: ["cc-event:di:proposal:1", "UX 根拠: 見守る演出", "praeforma-fragment:f1"],
    }));
    expect(t.records.map((r) => r.kind)).toEqual([
      "gen5-triage", "gen5-tide-closed", "gen5-tide-opened", "gen5-spec-synced", "gen5-relayed",
    ]);
    // 同期が中継より先 (仕様の修正はループの中で同期的に)。
    expect(t.specs.sync.mock.invocationCallOrder[0]!).toBeLessThan(t.conflux.propose.mock.invocationCallOrder[0]!);
  });

  it("既にある潮流へは開かずに送る", async () => {
    const t = setup({ tides: ["jump-feel"] });
    await t.proposal.run(job(), PROJECT);
    expect(t.calls).not.toContain("tide-open");
    expect(t.conflux.openTide).not.toHaveBeenCalled();
  });

  it("drop は理由を cc:gen5-triage に積んで終わる (中継も同期もしない)", async () => {
    const t = setup({ outputs: { "po-triage": { ok: true, value: { action: "drop", reason: "UX 基準に反する" } }, "tide-close": { ok: true, value: { close_tides: [] } } } });
    const outcome = await t.proposal.run(job(), PROJECT);
    expect(outcome.kind).toBe("done");
    expect(t.records[0]).toMatchObject({ kind: "gen5-triage", origin: "ai", summary: "見送り: UX 基準に反する" });
    expect(t.specs.sync).not.toHaveBeenCalled();
    expect(t.conflux.propose).not.toHaveBeenCalled();
  });

  it("T9a で断られたら保留 (回数に数えない) にして、 理由を cc:gen5-triage (origin system) に積む", async () => {
    const reason = "personal_contract_unattended_launch_refused: origin=self-automation。";
    const t = setup({ outputs: { "po-triage": { ok: false, kind: "refused", reason } } });
    const outcome = await t.proposal.run(job(), PROJECT);
    expect(outcome).toMatchObject({ kind: "retry", delayMs: GEN5_REFUSED_RETRY_MS, countAttempt: false });
    expect(t.records).toEqual([expect.objectContaining({ kind: "gen5-triage", origin: "system", summary: expect.stringContaining(reason) })]);
    expect(t.conflux.propose).not.toHaveBeenCalled();
  });

  it("Praeforma の同期が済まなければ中継せず保留し、 再試行では済んだ段 (振り分け・閉じる・開く) を飛ばす", async () => {
    const t = setup({ spec: { ok: false, reason: "再構築案を作れませんでした: busy" } });
    const held = await t.proposal.run(job(), PROJECT);
    expect(held).toMatchObject({ kind: "retry", countAttempt: false });
    expect(t.conflux.propose).not.toHaveBeenCalled();
    expect(t.records.at(-1)).toMatchObject({ kind: "gen5-spec-sync-held", origin: "system" });

    const retry = setup();
    const outcome = await retry.proposal.run(job(held.payload ?? null, 0), PROJECT);
    expect(outcome.kind).toBe("done");
    expect(retry.calls).toEqual(["spec-sync"]);
    expect(retry.conflux.closeTide).not.toHaveBeenCalled();
  });

  it("形の合わない出力は上限まで再試行し、 超えたら失敗を積む", async () => {
    const t = setup({ outputs: { "po-triage": { ok: false, kind: "invalid", reason: "po-triage: 形が合いません: action" } } });
    let payload: string | null = null;
    let outcome = await t.proposal.run(job(payload), PROJECT);
    for (let i = 0; i < 5 && outcome.kind === "retry"; i += 1) {
      payload = outcome.payload ?? null;
      outcome = await t.proposal.run(job(payload), PROJECT);
    }
    expect(outcome.kind).toBe("failed");
    expect(t.calls.filter((name) => name === "po-triage")).toHaveLength(3);
    expect(t.records).toEqual([expect.objectContaining({ kind: "gen5-triage-failed" })]);
  });

  it("試作枠が埋まっていれば後で再送し (回数に数えない)、 閉じた潮流は理由を積んで終える", async () => {
    const capacity = setup({ tides: ["jump-feel"], propose: { kind: "capacity_reached", message: "variant_capacity_reached" } });
    expect(await capacity.proposal.run(job(), PROJECT)).toMatchObject({ kind: "retry", countAttempt: false });
    expect(capacity.records.at(-1)).toMatchObject({ kind: "gen5-relay-deferred" });

    const closed = setup({ tides: ["jump-feel"], propose: { kind: "tide_closed", message: "tide_closed" } });
    expect(await closed.proposal.run(job(), PROJECT)).toMatchObject({ kind: "failed", reason: "tide_closed" });
    expect(closed.records.at(-1)).toMatchObject({ kind: "gen5-relay-rejected" });
  });
});
