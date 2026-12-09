import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { DailyGoalDayRepository } from "./day-repository.js";
import { testDbPort } from "../../tests/helpers/db.js";

const databases: Database.Database[] = [];
afterEach(() => { for (const db of databases.splice(0)) db.close(); });
function setup() { const db = new Database(":memory:"); databases.push(db); return new DailyGoalDayRepository(testDbPort(db)); }

describe("DailyGoalDayRepository (7. 通知 / 8. まとめと記載 / CC-INV-03)", () => {
  it("records 目標なし and the reminder intent only once", async () => {
    const days = setup();
    expect(await days.recordNoGoal("2026-10-10", "u", 1)).toBe(true);
    expect(await days.recordNoGoal("2026-10-10", "v", 2)).toBe(false);
    expect(await days.get("2026-10-10")).toMatchObject({ noGoalBy: "u", noGoalAt: 1 });
    expect(await days.claimReminder("2026-10-11", 3)).toBe(true);
    expect(await days.claimReminder("2026-10-11", 4)).toBe(false);
    await days.reminderPosted("2026-10-11", "m1", 5);
    expect(await days.get("2026-10-11")).toMatchObject({ reminderState: "posted", reminderMessageId: "m1" });
  });

  it("advances the close stages with CAS and skips days without a summary", async () => {
    const days = setup();
    await days.ensure("2026-10-10", 1);
    expect(await days.advanceClose("2026-10-10", "none", "stopping", 2)).toBe(true);
    expect(await days.advanceClose("2026-10-10", "none", "stopping", 3)).toBe(false);
    expect(await days.saveSummary("2026-10-10", null, 4)).toBe(true);
    expect(await days.get("2026-10-10")).toMatchObject({ closeState: "skipped", diaryState: "skipped", noteState: "skipped" });
    expect(await days.unfinished()).toEqual([]);
  });

  it("keeps unwritten and unknown journal states for a later retry and resets them for a manual resend", async () => {
    const days = setup();
    await days.ensure("2026-10-10", 1);
    await days.advanceClose("2026-10-10", "none", "stopping", 2);
    await days.saveSummary("2026-10-10", { title: "t", markdown: "m" }, 3);
    expect(await days.claimJournal("2026-10-10", "diary", 4)).toBe(true);
    await days.journalFailed("2026-10-10", "diary", "unknown", "timeout", 100, 5);
    expect(await days.claimJournal("2026-10-10", "note", 6)).toBe(true);
    await days.journalWritten("2026-10-10", "note", { noteId: "n1", url: "http://memoria/n1" }, 7);
    expect(await days.get("2026-10-10")).toMatchObject({ diaryState: "unknown", noteState: "written", noteId: "n1", nextAttemptAt: 100 });
    expect((await days.unfinished()).map((d) => d.businessDate)).toEqual(["2026-10-10"]);
    expect(await days.resetJournal("2026-10-10", 8)).toBe(false);
    await days.advanceClose("2026-10-10", "summarized", "journaled", 9);
    expect(await days.resetJournal("2026-10-10", 10)).toBe(true);
    expect(await days.get("2026-10-10")).toMatchObject({ diaryState: "none", noteState: "none", nextAttemptAt: 0 });
  });
});
