/**
 * 写しの計画 (copy-plan.ts) が、 凍結した Postgres の baseline と同じ表・列・型を持つことを確かめる
 * (spec/feature/db-copy.md)。 baseline と道具の列がずれたら、 写す前に気づく。
 */

import { describe, expect, it } from "vitest";

import { CLOUD_AWS_POSTGRES_BASELINE } from "../postgres/baselines/cloud-aws.js";
import { CLOUD_COLAB_POSTGRES_BASELINE } from "../postgres/baselines/cloud-colab.js";
import { CLOUD_OBSERVATION_POSTGRES_BASELINE } from "../postgres/baselines/cloud-observation.js";
import { CONCORDIA_POSTGRES_BASELINE } from "../postgres/baselines/concordia.js";
import { GLAB_UNITY_HUB_POSTGRES_BASELINE } from "../postgres/baselines/glab-unity-hub.js";
import { buildCopyPlan, SCHEMA_META_LOCAL_KEYS } from "./copy-plan.js";
import { COPY_STORES, openMigratedSqlite, type CopyStoreName } from "./copy-stores.js";

const BASELINES: Record<CopyStoreName, readonly string[]> = {
  concordia: CONCORDIA_POSTGRES_BASELINE,
  cloud_observation: CLOUD_OBSERVATION_POSTGRES_BASELINE,
  cloud_aws: CLOUD_AWS_POSTGRES_BASELINE,
  cloud_colab: CLOUD_COLAB_POSTGRES_BASELINE,
  glab_unity_hub: GLAB_UNITY_HUB_POSTGRES_BASELINE,
};

const TYPES: Record<string, string> = { bigint: "bigint", "double precision": "double", text: "text", bytea: "bytea", timestamptz: "timestamptz" };

/** baseline の CREATE TABLE から「表 → 列:型」を読む。 */
function baselineColumns(statements: readonly string[]): Map<string, string[]> {
  const tables = new Map<string, string[]>();
  for (const statement of statements) {
    const head = /^CREATE TABLE "([^"]+)" \(\n/.exec(statement);
    if (!head) continue;
    const columns: string[] = [];
    for (const line of statement.split("\n").slice(1)) {
      const match = /^ {2}"([^"]+)" (bigint|double precision|text|bytea|timestamptz)\b/.exec(line);
      if (match) columns.push(`${match[1]}:${TYPES[match[2]!]}`);
    }
    tables.set(head[1]!, columns);
  }
  return tables;
}

describe("db copy plan", () => {
  it.each(COPY_STORES)("matches the frozen Postgres baseline of %s", async (store) => {
    const canonical = await openMigratedSqlite(store, ":memory:");
    try {
      const plan = buildCopyPlan(store, canonical);
      const expected = baselineColumns(BASELINES[store]);
      const planned = new Map(plan.tables
        .filter((table) => table.name !== "schema_meta")
        .map((table) => [table.name, [
          ...table.columns.filter((column) => !(table.copiesRowid && column.name === "rowid")).map((column) => `${column.name}:${column.type}`),
          ...(table.copiesRowid || table.postgresOnlyColumns.length > 0 ? ["rowid:bigint"] : []),
        ].sort()]));
      expect(new Map([...expected].map(([name, columns]) => [name, [...columns].sort()]))).toEqual(planned);
    } finally {
      await canonical.close();
    }
  });

  it("orders parents before children, copies rowid where the baseline numbers it, and keeps the ledger keys local", async () => {
    const canonical = await openMigratedSqlite("concordia", ":memory:");
    try {
      const plan = buildCopyPlan("concordia", canonical);
      const names = plan.tables.map((table) => table.name);
      expect(names).not.toContain("schema_migrations");
      expect(names.indexOf("major_inject_history")).toBeLessThan(names.indexOf("major_inject_file_ops"));
      const activity = plan.tables.find((table) => table.name === "auto_loop_activity")!;
      expect(activity).toMatchObject({ copiesRowid: true, identity: { column: "rowid", autoincrement: false } });
      expect(plan.tables.find((table) => table.name === "session_messages")).toMatchObject({
        copiesRowid: false,
        postgresOnlyColumns: ["rowid"],
        identity: { column: "id", autoincrement: true },
      });
      expect(plan.tables.find((table) => table.name === "schema_meta")?.excludedKeys).toEqual(SCHEMA_META_LOCAL_KEYS);
      expect(plan.ledger.size).toBeGreaterThan(0);
    } finally {
      await canonical.close();
    }
  });

  it("types the GLab-UnityHub time columns as timestamptz", async () => {
    const canonical = await openMigratedSqlite("glab_unity_hub", ":memory:");
    try {
      const tokens = buildCopyPlan("glab_unity_hub", canonical).tables.find((table) => table.name === "glab_unity_tokens")!;
      expect(tokens.columns.find((column) => column.name === "created_at")?.type).toBe("timestamptz");
    } finally {
      await canonical.close();
    }
  });
});
