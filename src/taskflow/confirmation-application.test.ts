import { expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { applyConfirmations } from "./confirmation-application.js";
import type { ActioBinding } from "./actio-binding.js";
import { TriageRepository } from "./triage-repository.js";
import { scanTriage, triageBindingKey } from "./triage-scan.js";
import type { TriageTask } from "./triage-policy.js";

const day = "2026-12-03";
const binding: ActioBinding = {
  repoPath: "E:/Cc", project: "Concordia", projectId: "Cc", ownerId: "actio-local",
  authMode: "loopback", subsidiaryId: null, teamId: null,
};

it("pages 203 snapshot rows, limits updates to selected revisions, and never requeues uncertain results", async () => {
  const db = makeTestDb();
  try {
    const repository = new TriageRepository(testDbPort(db));
    const reviews: TriageTask[] = Array.from({ length: 203 }, (_, index) => ({
      id: String(index).padStart(3, "0"), title: `[確認] Cc #${index}`, revision: "a".repeat(64),
      body: "PR", prs: ["https://github.com/LUDIARS/Concordia/pull/42"], source: null, team: null,
      status: "open", working: false, createdAt: day, lastChanged: day,
    }));
    const unavailable = { ...binding, project: "Actio", projectId: "At" };
    const snapshot = await scanTriage({ date: day, now: 1, bindings: async () => [binding, unavailable], list: async project => {
      if (project === unavailable) throw new Error("offline");
      return [...reviews, { ...reviews[0]!, id: "work", title: "Work task" }];
    } });
    await repository.reserve(day, 1);
    await repository.save(snapshot.report, snapshot.proposals, snapshot.confirmations);
    const checksheet = repository.confirmations;
    const active = new Set<string>();
    const projects = await checksheet.projects(day, active);
    expect(projects).toMatchObject([{ name: "Actio", error: "unavailable", total: 0 }, { name: "Concordia", total: 203, unknown: 0 }]);
    const project = projects[1]!.id;
    expect(await checksheet.page(day, project, 0, active)).toHaveLength(25);
    expect(await checksheet.page(day, project, 8, active)).toHaveLength(3);
    expect(await checksheet.page(day, project, 9, active)).toEqual([]);
    const selected = { taskId: "000", revision: reviews[0]!.revision, action: "confirmed", note: "" } as const;
    expect(await checksheet.submit(day, project, [{ ...selected, revision: "wrong" }], "admin", 2)).toBe(0);
    expect(await checksheet.submit(day, project, [selected], "admin", 3)).toBe(1);
    expect(await checksheet.submit(day, project, [selected], "second-admin", 4)).toBe(0);
    const recordConfirmation = vi.fn(async () => "unknown" as const);
    const apply = () => applyConfirmations({ repository: checksheet, bindings: async () => [binding], active,
      client: { recordConfirmation }, ownsWork: () => true });
    await Promise.all([apply(), apply()]);
    await apply();
    expect(recordConfirmation).toHaveBeenCalledTimes(1);
    expect((await checksheet.projects(day, active))[1]).toMatchObject({ unknown: 1, queued: 0 });
    expect((await checksheet.page(day, project, 0, active))?.slice(0, 2))
      .toMatchObject([{ taskId: "000", outcome: "unknown", actor: "admin" }, { taskId: "001", outcome: null }]);
    const nextDay = "2026-12-04";
    await checksheet.save(nextDay, false, [{ name: binding.project, bindingKey: triageBindingKey(binding),
      items: [{ ...reviews[0]!, revision: "b".repeat(64) }] }]);
    const nextProject = (await checksheet.projects(nextDay, active))[0]!;
    expect(nextProject.unknown).toBe(1);
    expect(await checksheet.submit(nextDay, nextProject.id, [{ ...selected, revision: "b".repeat(64) }], "admin", 5)).toBe(0);
  } finally {
    db.close();
  }
});
