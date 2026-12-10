import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";

import { createSqliteDbPort } from "../db/port/sqlite-driver.js";
import type { DbPort } from "../db/port/types.js";
import { CloudObservationDeliveryMapRepo } from "./delivery-map-repo.js";
import { openObservationDb } from "./observation-db.js";
import { ObservationPersonalDataRepo } from "./personal-data-repo.js";
import { ObservationRetentionRepo } from "./retention-repo.js";
import { OBSERVATION_RUN_CAPACITY, ObservationStore } from "./store.js";

const DAY = 24 * 60 * 60 * 1000;
const cleanups: Array<() => Promise<void>> = [];
afterEach(async () => { for (const cleanup of cleanups.splice(0).reverse()) await cleanup(); });

async function fixture() {
  const root = await mkdtemp(join(tmpdir(), "cc-observation-retention-"));
  const store = await ObservationStore.open(root);
  const db = await openObservationDb(root);
  cleanups.push(async () => { await store.close(); await db.close(); await rm(root, { recursive: true, force: true }); });
  return { root, store, db, repo: new ObservationRetentionRepo(db) };
}

const progress = (message: string) => ({ id: "p", sequence: 1, kind: "progress", message });
const question = { id: "q", sequence: 1, kind: "question", questionId: "height", message: "How tall?" };

describe("observation retention", () => {
  it("frees the 200-run capacity once the bodies of old runs are cleared", async () => {
    const { store, repo } = await fixture();
    for (let i = 0; i < OBSERVATION_RUN_CAPACITY; i += 1) await store.receive("tokyo", `run-${i}`, progress("step"), 1000);
    await expect(store.receive("tokyo", "late", progress("step"), 2000)).rejects.toThrow("observation_run_capacity_reached");

    const now = 1000 + 31 * DAY;
    expect(await repo.clearBodiesOlderThan(now - 30 * DAY, 500, now)).toBe(OBSERVATION_RUN_CAPACITY);
    await store.receive("tokyo", "late", progress("step"), now);
    expect((await store.list()).map((run) => run.attempt)).toEqual(["late"]);
    await expect(store.receive("tokyo", "run-0", { ...progress("again"), id: "p2", sequence: 2 }, now)).rejects.toThrow("observation_expired");
  });

  it("clears summaries, questions, answers and event messages but keeps the run until 180 days", async () => {
    const { store, repo } = await fixture();
    await store.receive("tokyo", "trial", question, 1000);
    await store.answer("tokyo", "trial", "height", "10 floors", "123", 2000);
    expect(await repo.clearBodiesOlderThan(2000 + 1, 10, 5000)).toBe(1);
    const run = await store.get("tokyo", "trial");
    expect(run?.state.question?.text).toBe("");
    expect(run?.state.question?.answer?.text).toBe("");
    expect((await store.events("tokyo", "trial", 0))[0]?.message).toBe("");
    expect(await repo.clearBodiesOlderThan(2000 + 1, 10, 5000)).toBe(0);
    expect(await repo.deleteRunsOlderThan(2000, 10)).toBe(0);
    expect(await repo.deleteRunsOlderThan(2001, 10)).toBe(1);
    expect(await store.get("tokyo", "trial")).toBeNull();
    expect(await repo.hasRun("tokyo", "trial")).toBe(false);
  });

  it("deletes previews only once they were delivered and the period passed", async () => {
    const { store, repo } = await fixture();
    const bytes = Buffer.from([255, 216, 0, 255, 217]);
    await store.savePreview("tokyo", "trial", "image", bytes, 1000);
    await store.receive("tokyo", "trial", { id: "e", sequence: 1, kind: "preview", previewId: "image", message: "Walls" }, 1000);
    expect(await repo.deleteDeliveredPreviewsOlderThan(10 * DAY, 10)).toBe(0);
    await store.markPreviewDelivered("tokyo", "trial", "image", 2000);
    expect(await repo.deleteDeliveredPreviewsOlderThan(2000, 10)).toBe(0);
    expect(await repo.deleteDeliveredPreviewsOlderThan(2001, 10)).toBe(1);
    expect(await store.preview("tokyo", "trial", "image")).toBeNull();
  });

  it("exports and erases only the answers of the requested person", async () => {
    const { store, db } = await fixture();
    await store.receive("tokyo", "mine", question, 1000);
    await store.answer("tokyo", "mine", "height", "10 floors", "123", 2000);
    await store.receive("tokyo", "other", question, 1000);
    await store.answer("tokyo", "other", "height", "3 floors", "456", 2000);
    const people = new ObservationPersonalDataRepo(db);
    expect(await people.exportAnswers("123")).toEqual([{ target: "tokyo", attempt: "mine", question: "How tall?", answer: "10 floors", answered_at: 2000 }]);
    expect(await people.eraseAnswers("123")).toBe(1);
    expect(await people.eraseAnswers("123")).toBe(0);
    expect(await people.exportAnswers("123")).toEqual([]);
    const erased = await store.get("tokyo", "mine");
    expect(erased?.state.question?.answer).toMatchObject({ text: "", authorId: "redacted" });
    expect((await store.get("tokyo", "other"))?.state.question?.answer).toMatchObject({ text: "3 floors", authorId: "456" });
  });
});

describe("delivery map in the main DB", () => {
  let main: DbPort;
  afterEach(async () => { await main?.close(); });

  it("deletes the thread and question mapping of runs that no longer exist", async () => {
    main = createSqliteDbPort(new Database(":memory:"));
    await main.exec("CREATE TABLE discord_config (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
    const put = (key: string, value: unknown) => main.exec("INSERT INTO discord_config (key, value) VALUES (?, ?)", [key, JSON.stringify(value)]);
    await put("cloud_observation_thread:tokyo:gone", { target: "tokyo", attempt: "gone", threadId: "t1" });
    await put("cloud_observation_thread_index:t1", { target: "tokyo", attempt: "gone" });
    await put("cloud_observation_question:t1", { target: "tokyo", attempt: "gone", questionId: "q" });
    await put("cloud_observation_thread:tokyo:live", { target: "tokyo", attempt: "live", threadId: "t2" });
    await put("other_setting", { target: "tokyo", attempt: "gone" });
    const repo = new CloudObservationDeliveryMapRepo(main);
    expect(await repo.deleteOrphans(async (_target, attempt) => attempt === "live", 100)).toBe(3);
    const left = (await main.query<{ key: string }>("SELECT key FROM discord_config ORDER BY key")).map((row) => row.key);
    expect(left).toEqual(["cloud_observation_thread:tokyo:live", "other_setting"]);
  });
});
