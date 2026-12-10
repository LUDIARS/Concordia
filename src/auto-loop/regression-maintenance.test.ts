import Database from "better-sqlite3";
import { afterEach, describe, expect, it, vi } from "vitest";
import { parseRegressionArtifact } from "./regression-artifact.js";
import { RegressionMaintenance, type RegressionPr } from "./regression-maintenance.js";
import { isRegressionMerge, regressionLifetime } from "./regression-policy.js";
import type { Candidate } from "./policy.js";
import type { RegressionJob } from "./regression-repository.js";
import { AutoLoopRepository } from "./repository.js";
import { testDbPort } from "../../tests/helpers/db.js";

const ORIGIN = "actio:original";
const FIRST_DAY = Date.parse("2026-12-02T19:00:00.000Z");
const DAY = 86_400_000;
const ARTIFACT = { paths: ["tests/temporary.spec.ts"] };
const dbs: Database.Database[] = [];
afterEach(() => { for (const db of dbs.splice(0)) db.close(); });

async function fixture() {
  const db = new Database(":memory:");
  dbs.push(db);
  const repository = new AutoLoopRepository(testDbPort(db));
  const task: Candidate = { project: "Cc", reference: ORIGIN, title: "change", repoPath: "/cc",
    status: "pending", priority: null, createdAt: "2026-12-01", category: "test" };
  await repository.setEnabled("Cc", true);
  await repository.reserve(task, "v1", "source-run", 3, 10, 0);
  await repository.advance((await repository.task(ORIGIN))!, "completed", "source-pr", FIRST_DAY);
  let now = FIRST_DAY;
  let hasMerges = true;
  const sources = vi.fn(async (day: string) => hasMerges && day === "2026-12-02" ? [{
    sourceDay: day, project: "Cc", repoPath: "/cc", origin: "owner/repo", merges: [
      { id: "source-pr", title: "Auto-loop change", revision: "sha", reference: ORIGIN, category: "test", teamId: null },
      { id: "manual-pr", title: "Manual change", revision: "sha2", reference: null, category: null, teamId: null },
    ],
  }] : []);
  const attempts = new Map<string, { status: "active" | "passed" | "failed" | "unknown"; pr: RegressionPr | null }>();
  const jobs: RegressionJob[] = [];
  const dispatch = vi.fn(async (job: RegressionJob) => {
    jobs.push(job);
    attempts.set(job.runId, { status: "active", pr: null });
    return true;
  });
  const issue = vi.fn(async () => "actio:issue");
  const warn = vi.fn();
  const capacity = { limit: 1, globalLimit: 1, globalUsed: 0 };
  const retention = { days: 7, runs: 7 };
  const dependencies: ConstructorParameters<typeof RegressionMaintenance>[0] = {
    repository, sources, dispatch, issue, warn, capacity: () => capacity, retention: () => retention, now: () => now,
    attempt: async (job) => attempts.get(job.runId) ?? null, readArtifact: async () => ARTIFACT,
    verifyRemoval: vi.fn(async () => {}),
  };
  const tick = (ownsWork = true) => new RegressionMaintenance(dependencies).run(() => ownsWork);
  const finishPr = (stage: "create" | "remove", status = "merged") => {
    const job = jobs.findLast(item => item.stage === stage)!;
    attempts.set(job.runId, { status: "unknown", pr: { id: `${stage}-pr`, revision: "sha", status, updatedAt: now } });
  };
  const finishRun = (status: "passed" | "failed" | "unknown") => {
    const job = jobs.findLast(item => item.stage === "run")!;
    attempts.set(job.runId, { status, pr: null });
  };
  return { db, repository, jobs, dispatch, tick, sources, capacity, retention, issue, warn, finishPr, finishRun,
    setNow: (value: number) => { now = value; }, clearMerges: () => { hasMerges = false; } };
}

describe("temporary auto-loop regressions", () => {
  it("requires an enabled merged source and shares both admission limits", async () => {
    const f = await fixture();
    await f.repository.setEnabled("Cc", false);
    await f.tick();
    expect(f.jobs).toHaveLength(0);
    expect(f.sources).not.toHaveBeenCalled();
    await f.repository.setCategoryEnabled("test", true);
    f.capacity.globalUsed = 1;
    await f.tick();
    expect(f.jobs).toHaveLength(0);
    f.capacity.globalUsed = 0;
    await f.tick();
    expect(f.jobs.map(job => job.stage)).toEqual(["create"]);
    expect((await f.repository.regressions.current())[0].merges.map(merge => merge.id)).toEqual(["source-pr"]);
    expect((await f.repository.regressions.slotsUsed())).toBe(1);
    expect(await f.repository.reserve({ project: "Cc", category: "test", reference: "actio:other", title: "other",
      repoPath: "/cc", status: "pending", priority: null, createdAt: "" }, "v", "other", 1, 1, 0)).toBe(false);
  });

  it("aggregates auto-loop and manual merges once, even when capacity delays dispatch", async () => {
    const f = await fixture();
    f.capacity.globalUsed = 1;
    await f.tick();
    expect(f.jobs).toEqual([]);
    expect((await f.repository.regressions.current())[0].merges.map(merge => merge.id)).toEqual(["source-pr", "manual-pr"]);
    f.capacity.globalUsed = 0;
    await f.tick();
    await f.tick();
    expect(f.sources).toHaveBeenCalledExactlyOnceWith("2026-12-02");
    expect(f.jobs.map(job => job.stage)).toEqual(["create"]);
  });

  it("does not delegate creation when the closed day has no merges", async () => {
    const f = await fixture();
    f.clearMerges();
    await f.tick();
    expect(f.jobs).toEqual([]);
    expect((await f.repository.regressions.current())).toEqual([]);
  });

  it("continues after OFF, records one run a day and settles removal only after merge", async () => {
    const f = await fixture();
    await f.tick();
    await f.repository.setEnabled("Cc", false);
    f.finishPr("create", "open");
    await f.tick();
    expect(f.jobs.map(job => job.stage)).toEqual(["create"]);
    f.finishPr("create");
    await f.tick();
    expect((await f.repository.regressions.current())[0]).toMatchObject({
      artifact: ARTIFACT, createdOn: "2026-12-03", expiresOn: "2026-12-10",
    });
    f.finishRun("passed");
    await f.tick();
    await f.tick();
    expect(f.jobs.map(job => job.stage)).toEqual(["create", "run"]);
    expect((await f.repository.report("2026-12-03")).map(line => line.detail)).toEqual(expect.arrayContaining([
      expect.stringContaining("作成済み"), expect.stringContaining("日次実行 成功"),
    ]));
    f.setNow(FIRST_DAY + 6 * DAY);
    await f.tick();
    f.finishRun("passed");
    await f.tick();
    f.setNow(FIRST_DAY + 7 * DAY);
    await f.tick();
    expect(f.jobs.map(job => job.stage)).toEqual(["create", "run", "run", "remove"]);
    f.finishPr("remove", "open");
    await f.tick();
    expect((await f.repository.regressions.current())).toHaveLength(1);
    f.finishPr("remove");
    await f.tick();
    expect((await f.repository.regressions.current())).toHaveLength(0);
    expect((await f.repository.report("2026-12-10"))).toEqual(expect.arrayContaining([
      expect.objectContaining({ reference: "2026-12-02:Cc", detail: "削除済み PR remove-pr" }),
    ]));
  });

  it("records one linked issue across days and holds the failed test at expiry", async () => {
    const f = await fixture();
    await f.tick();
    f.finishPr("create");
    await f.tick();
    f.finishRun("failed");
    await f.tick();
    f.setNow(FIRST_DAY + 6 * DAY);
    await f.tick();
    f.finishRun("failed");
    await f.tick();
    f.setNow(FIRST_DAY + 7 * DAY);
    await f.tick();
    expect(f.issue).toHaveBeenCalledExactlyOnceWith(expect.objectContaining({
      merges: expect.arrayContaining([expect.objectContaining({ reference: ORIGIN })]),
    }));
    expect(f.jobs.map(job => job.stage)).toEqual(["create", "run", "run"]);
    expect((await f.repository.report("2026-12-10"))).toEqual([expect.objectContaining({ detail: expect.stringContaining("削除を保留") })]);
    expect((await f.repository.reportDates("2026-12-11"))).toContain("2026-12-10");
  });

  it("removes a passing test at the configured execution limit before its configured expiry", async () => {
    const f = await fixture();
    f.retention.days = 10;
    f.retention.runs = 1;
    await f.tick();
    f.finishPr("create");
    await f.tick();
    expect((await f.repository.regressions.current())[0]).toMatchObject({ expiresOn: "2026-12-13", maxRuns: 1 });
    f.finishRun("passed");
    await f.tick();
    expect(f.jobs.map(job => job.stage)).toEqual(["create", "run", "remove"]);
  });

  it("keeps the persisted correlation after a lost receipt and reconciles a later merge", async () => {
    const f = await fixture();
    f.dispatch.mockImplementationOnce(async job => {
      f.jobs.push(job);
      throw new Error("lost reply");
    });
    await f.tick();
    f.setNow(FIRST_DAY + 180_000);
    await f.tick();
    expect((await f.repository.regressions.slotsUsed())).toBe(0);
    expect(f.jobs).toHaveLength(1);
    f.finishPr("create");
    await f.tick(false);
    expect((await f.repository.regressions.current())[0]?.artifact).toEqual(ARTIFACT);
    expect(f.jobs).toHaveLength(1);
  });

  it("uses the 04:00 JST boundary and rejects destructive artifact paths", () => {
    const merge = { status: "merged", mergedAt: FIRST_DAY - 1, regressionJob: false };
    expect(isRegressionMerge(merge, "2026-12-02")).toBe(true);
    expect(isRegressionMerge({ ...merge, mergedAt: FIRST_DAY }, "2026-12-02")).toBe(false);
    expect(isRegressionMerge({ ...merge, status: "open" }, "2026-12-02")).toBe(false);
    expect(isRegressionMerge({ ...merge, regressionJob: true }, "2026-12-02")).toBe(false);
    expect(regressionLifetime(FIRST_DAY - 1)).toEqual({ createdOn: "2026-12-02", expiresOn: "2026-12-09" });
    expect(parseRegressionArtifact(JSON.stringify(ARTIFACT))).toEqual(ARTIFACT);
    for (const path of ["../other", "C:/file", "/root", "a\\b", ".Git/config", ".Concordia/file", "a//b", "a/NUL.txt", "a/test."]) {
      expect(() => parseRegressionArtifact(JSON.stringify({ paths: [path] }))).toThrow();
    }
    expect(() => parseRegressionArtifact(JSON.stringify({ paths: ["tests/a.ts", "tests/A.ts"] }))).toThrow();
  });
});
