import { describe, expect, it } from "vitest";
import type { Gen5EnabledProject, Gen5EventInput, Gen5ImplementLaunchResult, Gen5ImplementRequest, Gen5Job } from "./driver-ports.js";
import { Gen5ImplementJob, gen5ImplementBranch, readGen5ActioTaskId } from "./implement-job.js";

const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: "D:/MELPOT/ICEUnityProjects",
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay: null },
};
const ORIGIN_KEY = "cc:gen5-actio-task:x";
const JOB: Gen5Job = { key: "implement:x", kind: "implement", project_code: "ICE", origin_key: ORIGIN_KEY, state: "running", attempts: 0, next_attempt_at: 0, payload: null, last_error: null };

function run(result: Gen5ImplementLaunchResult, opts: { attempts?: number; origin?: boolean; personalProduct?: string | null } = {}) {
  const records: Gen5EventInput[] = [];
  const requests: Gen5ImplementRequest[] = [];
  const job = new Gen5ImplementJob({
    ledger: {
      latestSummary: async () => null, hasEvent: async () => false,
      findEvent: async () => (opts.origin === false ? null : {
        event_key: ORIGIN_KEY, source: "cc", kind: "gen5-actio-task", project_code: "ICE", target_key: "variant/1", origin: "system",
        summary: "Actio にタスクを作りました (t-1): 案 B を実装", ref_url: null,
      }),
    },
    writer: { record: async (input) => { records.push(input); return true; } },
    launcher: { launch: async (_project, request) => { requests.push(request); return result; } },
    personalProduct: opts.personalProduct === undefined ? "gen5-implement" : opts.personalProduct,
  });
  return job.run({ ...JOB, attempts: opts.attempts ?? 0 }, PROJECT).then((outcome) => ({ outcome, records, requests }));
}

describe("Gen5ImplementJob (CC-GEN5-DRIVE-09)", () => {
  it("Cc が作った Actio のタスクから実装のセッションを起こし cc:gen5-implement-started を積む", async () => {
    const branch = gen5ImplementBranch(ORIGIN_KEY);
    const { outcome, records, requests } = await run({ ok: true, branch });
    expect(outcome).toEqual({ kind: "done", payload: JSON.stringify({ taskId: "t-1", branch }) });
    expect(records).toEqual([expect.objectContaining({ kind: "gen5-implement-started", project_code: "ICE", target_key: "variant/1", summary: expect.stringContaining("t-1") })]);
    expect(requests).toHaveLength(1);
    expect(requests[0]).toMatchObject({ branch, personalProduct: "gen5-implement" });
    // 提出は Cc を通す (Revisor の CLI を直接使わない) ことをセッションへ伝える。
    expect(requests[0]!.prompt).toContain("Cc の手順で Revisor");
    expect(requests[0]!.prompt).toContain("t-1");
  });

  it("組織モード (名乗りなし) でも同じ要求を出し、 T9a の判断は起動側に任せる", async () => {
    const { requests } = await run({ ok: true, branch: "b" }, { personalProduct: null });
    expect(requests[0]!.personalProduct).toBeNull();
  });

  it("T9a で断られたら理由を積んで終える (再試行しない)", async () => {
    const { outcome, records } = await run({ ok: false, kind: "refused", reason: "PERSONAL_CONTRACT_REFUSED: x" });
    expect(outcome).toMatchObject({ kind: "failed" });
    expect(records).toEqual([expect.objectContaining({ kind: "gen5-implement-refused", summary: expect.stringContaining("T9a") })]);
  });

  it("起動できなければ回数つきで再試行し、 上限で失敗を積む", async () => {
    const first = await run({ ok: false, kind: "unavailable", reason: "コスト上限" });
    expect(first.outcome).toMatchObject({ kind: "retry", countAttempt: true });
    expect(first.records).toEqual([]);
    const last = await run({ ok: false, kind: "unavailable", reason: "コスト上限" }, { attempts: 9 });
    expect(last.outcome).toMatchObject({ kind: "failed" });
    expect(last.records).toEqual([expect.objectContaining({ kind: "gen5-implement-failed" })]);
  });

  it("要求が不正なら再試行せず失敗を積む / 元の記録が無ければ何も起こさない", async () => {
    expect((await run({ ok: false, kind: "invalid", reason: "repoPath なし" })).records).toEqual([expect.objectContaining({ kind: "gen5-implement-failed" })]);
    const missing = await run({ ok: true, branch: "b" }, { origin: false });
    expect(missing.outcome).toMatchObject({ kind: "failed" });
    expect(missing.requests).toEqual([]);
  });

  it("タスク ID を summary から読み、 ブランチ名は元の記録で決まる", () => {
    expect(readGen5ActioTaskId("Actio にタスクを作りました (t-9): x")).toBe("t-9");
    expect(readGen5ActioTaskId("ほか")).toBeNull();
    expect(gen5ImplementBranch("a")).toBe(gen5ImplementBranch("a"));
    expect(gen5ImplementBranch("a")).not.toBe(gen5ImplementBranch("b"));
    expect(gen5ImplementBranch("a")).toMatch(/^gen5\/implement-[0-9a-f]{12}$/);
  });
});
