import Database from "better-sqlite3";
import { expect, it } from "vitest";
import { autoLoopBusinessDate, type Candidate } from "./policy.js";
import { deliveryAction } from "./delivery.js";
import { AutoLoopRepository } from "./repository.js";

it("closes dates at 04:00 JST and reserves just one delivery across reopen", () => {
  const before = Date.parse("2026-12-01T18:59:59.999Z");
  expect(autoLoopBusinessDate(before)).toBe("2026-12-01");
  expect(autoLoopBusinessDate(before + 1)).toBe("2026-12-02");
  const db = new Database(":memory:");
  try {
    const first = new AutoLoopRepository(db);
    const task: Candidate = { project: "Cc", title: "task", reference: "actio:task", repoPath: "/cc",
      status: "pending", priority: null, createdAt: "2026-12-01T00:00:00Z" };
    first.record(task, "v1", "implemented", "src/example.ts:2", before);
    expect(first.reportDates(autoLoopBusinessDate(before))).toEqual([]);
    expect(first.reportDates(autoLoopBusinessDate(before + 1))).toEqual(["2026-12-01"]);
    const key = "day:2026-12-01";
    expect(deliveryAction(null, first.reserveDelivery(key, "channel", before + 1), false)).toBe("send");
    const restarted = new AutoLoopRepository(db);
    expect(deliveryAction(null, restarted.reserveDelivery(key, "channel", before + 1), false)).toBe("reconcile");
    expect(deliveryAction(null, false, true)).toBe("recovered");
    restarted.delivered(key, "message");
    expect(deliveryAction(restarted.delivery(key)!.messageId, false, false)).toBe("skip");
    expect(restarted.reportDates(autoLoopBusinessDate(before + 1))).toEqual([]);
    expect(restarted.report("2026-12-01")).toMatchObject([{ project: "Cc", phase: "implemented" }]);
  } finally { db.close(); }
});
