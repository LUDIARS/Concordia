import { existsSync } from "node:fs";
import { mkdir, mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ObservationStore } from "../cloud-observation/store.js";
import { openAwsJournalDb } from "../cloud-work/aws-journal-db.js";
import { colabJournalPath } from "../cloud-work/colab-journal-db.js";
import { openGlabUnityHubDb } from "../glab-unity-hub/adapters/hub-db.js";
import { createRetentionRuntime } from "./retention-runtime.js";
import { sideStoreLocations, sideStoreSweepSources } from "./side-store-retention.js";

// 実データには触れない。 保管庫は毎回作る一時ディレクトリに置く。
let root: string;
beforeEach(async () => { root = await mkdtemp(join(tmpdir(), "cc-side-store-retention-")); });
afterEach(async () => { await rm(root, { recursive: true, force: true }); });

const DAY = 24 * 60 * 60 * 1000;
const silentLog = { info: () => {}, warn: () => {} };

describe("side store retention in the nightly sweep", () => {
  it("sweeps every side store that exists, cleans the delivery map and creates none that do not", async () => {
    const now = Date.UTC(2026, 11, 10, 2, 0, 0);
    const old = now - 200 * DAY;
    const cloudWorkRoot = join(root, "cloud-work");
    const observationRoot = join(root, "artifacts");
    const glabDbPath = join(root, "glab", "hub.sqlite");
    await mkdir(observationRoot);

    const observations = await ObservationStore.open(observationRoot);
    await observations.receive("tokyo", "old", { id: "p", sequence: 1, kind: "progress", message: "step" }, old);
    await observations.receive("tokyo", "recent", { id: "p", sequence: 1, kind: "progress", message: "step" }, now - DAY);
    await observations.close();

    const aws = await openAwsJournalDb(join(cloudWorkRoot, "aws", "runs.sqlite"));
    await aws.exec(`INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload, released_at)
      VALUES ('done', 's', 't', 'fp', ?, 0, ?, ?)`, [old, JSON.stringify({ job: { release: "confirmed" } }), old]);
    await aws.close();

    const glab = await openGlabUnityHubDb(glabDbPath);
    await glab.exec(`INSERT INTO glab_unity_audit (at, kind, operation, result) VALUES (?, 'ws', 'op', 'ok')`, [new Date(old).toISOString()]);
    await glab.close();

    const db = makeTestDb();
    db.prepare("INSERT INTO discord_config (key, value) VALUES (?, ?)")
      .run("cloud_observation_thread:tokyo:old", JSON.stringify({ target: "tokyo", attempt: "old" }));
    db.prepare("INSERT INTO discord_config (key, value) VALUES (?, ?)")
      .run("cloud_observation_thread:tokyo:recent", JSON.stringify({ target: "tokyo", attempt: "recent" }));
    const port = testDbPort(db);

    const runtime = createRetentionRuntime({
      db: port, env: {}, logArchiveDir: null, channelArchiveDir: null, delegationPromptsDir: null, logRowRetentionDays: 7,
      log: silentLog, nowMs: () => now,
      sideStores: sideStoreSweepSources(sideStoreLocations({ cloudWorkRoot, observationRoot, glabDbPath }), port, () => now),
    });
    const result = await runtime.run();
    expect(result.errors).toEqual([]);

    const after = await ObservationStore.open(observationRoot, true);
    expect(await after.get("tokyo", "old")).toBeNull();
    expect(await after.get("tokyo", "recent")).not.toBeNull();
    await after.close();
    expect((db.prepare("SELECT key FROM discord_config WHERE key LIKE 'cloud_observation_%'").all() as Array<{ key: string }>).map((row) => row.key))
      .toEqual(["cloud_observation_thread:tokyo:recent"]);

    const awsAfter = await openAwsJournalDb(join(cloudWorkRoot, "aws", "runs.sqlite"));
    expect(await awsAfter.query("SELECT id FROM aws_runs")).toEqual([]);
    await awsAfter.close();
    const glabAfter = await openGlabUnityHubDb(glabDbPath);
    expect(await glabAfter.query("SELECT id FROM glab_unity_audit")).toEqual([]);
    await glabAfter.close();

    expect(existsSync(colabJournalPath(join(cloudWorkRoot, "colab")))).toBe(false);
  });

  it("reports a side store that cannot be opened and still sweeps the rest", async () => {
    const now = Date.UTC(2026, 11, 10, 2, 0, 0);
    const port = testDbPort(makeTestDb());
    const runtime = createRetentionRuntime({
      db: port, env: {}, logArchiveDir: null, channelArchiveDir: null, delegationPromptsDir: null, logRowRetentionDays: 7,
      log: silentLog, nowMs: () => now,
      sideStores: [{ name: "broken", open: async () => { throw new Error("locked"); } }],
    });
    const result = await runtime.run();
    expect(result.errors).toEqual([{ step: "broken-open", message: "locked" }]);
  });

  it("skips the observation store when its directory does not exist yet", async () => {
    const sources = sideStoreSweepSources(
      sideStoreLocations({ cloudWorkRoot: join(root, "cloud-work"), observationRoot: join(root, "missing"), glabDbPath: join(root, "hub.sqlite") }),
      testDbPort(makeTestDb()), () => 0);
    for (const source of sources) expect(await source.open()).toBeNull();
    expect(existsSync(join(root, "missing"))).toBe(false);
    expect(sideStoreLocations({ cloudWorkRoot: root, observationRoot: " ", glabDbPath: "x" }).observationRoot).toBeNull();
  });
});
