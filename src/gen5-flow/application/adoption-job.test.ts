import { describe, expect, it } from "vitest";
import type { Gen5ActioTaskResult, Gen5EnabledProject, Gen5EventInput, Gen5Job } from "./driver-ports.js";
import { Gen5AdoptionJob } from "./adoption-job.js";

const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: null,
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay: null },
};
const JOB: Gen5Job = { key: "adoption:x", kind: "adoption", project_code: "ICE", origin_key: "cf-1", state: "running", attempts: 0, next_attempt_at: 0, payload: null, last_error: null };

function run(result: Gen5ActioTaskResult, attempts = 0) {
  const records: Gen5EventInput[] = [];
  const job = new Gen5AdoptionJob({
    ledger: { latestSummary: async () => null, hasEvent: async () => false,
      findEvent: async () => ({ event_key: "cf-1", source: "cf", kind: "adoption", project_code: "ICE", target_key: "variant/1", origin: "human", summary: "案 B を採用", ref_url: null }) },
    writer: { record: async (input) => { records.push(input); return true; } },
    actio: { create: async () => result },
  });
  return job.run({ ...JOB, attempts }, PROJECT).then((outcome) => ({ outcome, records }));
}

describe("Gen5AdoptionJob (CC-GEN5-DRIVE-05)", () => {
  it("採用 (人の採用でも) から Actio のタスクを作り cc:gen5-actio-task を積む", async () => {
    const { outcome, records } = await run({ ok: true, taskId: "t-1" });
    expect(outcome.kind).toBe("done");
    expect(records).toEqual([expect.objectContaining({ kind: "gen5-actio-task", summary: expect.stringContaining("t-1") })]);
  });

  it("binding が無ければ理由を積んで終える (再試行しない・止まらない)", async () => {
    const { outcome, records } = await run({ ok: false, retryable: false, reason: "このプロジェクトの Actio の紐付けがありません" });
    expect(outcome).toMatchObject({ kind: "failed" });
    expect(records).toEqual([expect.objectContaining({ kind: "gen5-actio-task-failed" })]);
  });

  it("Actio に届かなければ回数つきで再試行する", async () => {
    expect((await run({ ok: false, retryable: true, reason: "Actio に届きませんでした" })).outcome).toMatchObject({ kind: "retry", countAttempt: true });
    expect((await run({ ok: false, retryable: true, reason: "x" }, 9)).outcome).toMatchObject({ kind: "failed" });
  });
});
