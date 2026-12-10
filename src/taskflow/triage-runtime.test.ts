import { expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { TriageRepository } from "./triage-repository.js";
import { createTriageRuntime } from "./triage-runtime.js";
import type { ActioBinding } from "./actio-binding.js";
import { scanTriage } from "./triage-scan.js";
import { taskflowTriageRouter } from "../api/taskflow-triage.js";

it("reserves the JST date once across runtimes and reports a failed project separately", async () => {
  const db = makeTestDb();
  const repository = new TriageRepository(testDbPort(db));
  const bindings: ActioBinding[] = ["ready", "unavailable"].map(project => ({
    project, projectId: project, repoPath: `E:/${project}`, ownerId: "actio-local",
    authMode: "loopback", teamId: null, subsidiaryId: null,
  }));
  const listForTriage = vi.fn(async (binding: ActioBinding) => {
    if (binding.project === "unavailable") throw new Error("Actio failed");
    return [];
  });
  const make = () => createTriageRuntime({
    repository, bindings: async () => bindings, now: () => Date.parse("2026-12-02T23:00:00Z"),
    canRun: () => true, warn: vi.fn(), client: { listForTriage, cancelTriagedTask: vi.fn(), recordConfirmation: vi.fn() },
  });
  const runtime = make();
  const router = taskflowTriageRouter(runtime);
  const started = await router.request("/run", { method: "POST" });
  expect(started.status).toBe(202);
  expect(await started.json()).toMatchObject({ date: "2026-12-03" });
  expect(await make().run()).toBe("2026-12-03");
  await vi.waitFor(async () => expect((await runtime.read())?.status).toBe("ready"));
  const report = await router.request("/?date=2026-12-03");
  expect(report.headers.get("Cache-Control")).toBe("no-store");
  expect(await report.json()).toMatchObject({ summary: expect.stringContaining("取得失敗・時間切れ 1 / 2") });
  expect(listForTriage).toHaveBeenCalledTimes(2);
  db.close();
});

it("persists approval against only the inspected records and accepts one decision", async () => {
  const db = makeTestDb();
  const repository = new TriageRepository(testDbPort(db));
  const date = "2026-12-03";
  const binding: ActioBinding = {
    repoPath: "E:/Cc", project: "Concordia", projectId: "Cc", ownerId: "actio-local",
    authMode: "loopback", subsidiaryId: null, teamId: null,
  };
  const inspected = { id: "first", revision: "1", title: "未達受け入れ条件: C-1", body: "証跡",
    team: null, status: "open", working: false, prs: [], source: "concordia.taskflow.v3",
    createdAt: "2026-11-01T00:00:00Z", lastChanged: "2026-11-01T00:00:00Z" };
  const { report, proposals } = await scanTriage({ date, now: 1, bindings: async () => [binding], list: async () => [inspected] });
  expect(await repository.reserve(date, 1)).toBe(true);
  await repository.save(report, proposals);
  const id = proposals[0]!.id;
  expect(await repository.claimCard(id, async () => 42)).toBe(42);
  const record = vi.fn(async () => {});
  expect(await repository.decide(42, "human", "approved", record)).toBe(true);
  expect(await repository.decide(42, "human", "approved", record)).toBe(false);
  expect(record).toHaveBeenCalledTimes(1);
  expect((await repository.approved())[0]?.plan.items.map(item => item.task.id)).toEqual(["first"]);
  expect(await repository.claimApplication(id)).toBe(true);
  expect(await repository.claimApplication(id)).toBe(false);
  expect(await repository.claimWrite(proposals[0]!.bindingKey, inspected)).toBe(true);
  expect(await repository.claimWrite(proposals[0]!.bindingKey, inspected)).toBe(false);
  db.close();
});
