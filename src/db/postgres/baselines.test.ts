import { describe, expect, it } from "vitest";

import { PostgresTarget } from "../db-target.js";
import { BASELINE_TARGETS, buildBaseline, type BaselineTargetName } from "./baseline-targets.js";
import { CLOUD_AWS_POSTGRES_BASELINE } from "./baselines/cloud-aws.js";
import { CLOUD_COLAB_POSTGRES_BASELINE } from "./baselines/cloud-colab.js";
import { CLOUD_OBSERVATION_POSTGRES_BASELINE } from "./baselines/cloud-observation.js";
import { CONCORDIA_POSTGRES_BASELINE } from "./baselines/concordia.js";
import { GLAB_UNITY_HUB_POSTGRES_BASELINE } from "./baselines/glab-unity-hub.js";
import { CONCORDIA_POSTGRES_MIGRATIONS } from "./concordia-migrations.js";
import { openPostgresPort } from "./open-postgres.js";
import { SIDE_STORE_POSTGRES_MIGRATIONS } from "./side-store-migrations.js";

const FROZEN: Record<BaselineTargetName, readonly string[]> = {
  concordia: CONCORDIA_POSTGRES_BASELINE,
  cloud_observation: CLOUD_OBSERVATION_POSTGRES_BASELINE,
  cloud_aws: CLOUD_AWS_POSTGRES_BASELINE,
  cloud_colab: CLOUD_COLAB_POSTGRES_BASELINE,
  glab_unity_hub: GLAB_UNITY_HUB_POSTGRES_BASELINE,
};

describe("Postgres baselines", () => {
  it.each(BASELINE_TARGETS)("%s matches the latest SQLite schema (regenerate with tools/generate-postgres-baselines.mjs only before it is applied)", async (target) => {
    // 食い違ったら、 SQLite の台帳に版を足した印。 Postgres の台帳にも同じ変更の版を足す。
    expect(await buildBaseline(target)).toEqual(FROZEN[target]);
  });

  it("starts every Postgres ledger at version 1 with its baseline", () => {
    expect(CONCORDIA_POSTGRES_MIGRATIONS.map((migration) => [migration.version, migration.name])).toEqual([[1, "concordia-baseline"]]);
    for (const [name, migrations] of Object.entries(SIDE_STORE_POSTGRES_MIGRATIONS)) {
      expect(migrations.map((migration) => migration.version), name).toEqual([1]);
    }
  });

  it("keeps the main DB's first-use tables, rowid columns and delegation indexes in the baseline", () => {
    const text = CONCORDIA_POSTGRES_BASELINE.join("\n");
    for (const table of ["auto_loop_tasks", "daily_goals", "knowledge_flow_articles", "sprint_dialogues", "actio_triage_proposals", "discord_meeting_handoff"]) {
      expect(text).toContain(`CREATE TABLE "${table}" (`);
    }
    expect(text).toContain(`CREATE INDEX "idx_sessions_delegation_run" ON "sessions" ((`);
    expect(text).not.toMatch(/json_(extract|type|valid)\(/);
    expect(text).not.toContain("AUTOINCREMENT");
  });

  it("refuses a schema name that cannot be placed in SQL before connecting", async () => {
    await expect(openPostgresPort(new PostgresTarget("postgres://db.invalid/x"), { schema: "Bad-Name" })).rejects.toThrow(/schema name/);
  });
});
