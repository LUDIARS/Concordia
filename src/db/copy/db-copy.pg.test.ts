/**
 * 写しの道具を実際の Postgres に向けて確かめる (spec/feature/db-copy.md)。 写す元は合成した SQLite
 * (tests/helpers/db-copy-fixture.ts)。 TEST_DATABASE_URL が要る (spec/design/db-port.md §15.8)。 無ければ beforeAll で落ちる。
 *
 * 1 つの使い捨ての DB の上で順に進める: 断り → 試し実行 (何も残らない・sequence が戻る) → 写す → 2 回目は断る →
 * 確かめ (jsonb の鍵の順番が変わっても同じ) → 逆向き → 別の保管庫 (bytea・timestamptz・スキーマ)。
 */

import { existsSync } from "node:fs";
import { join } from "node:path";
import { afterAll, beforeAll, describe, expect, it } from "vitest";

import { copyTempDir, createStoreFile, seedConcordia, seedGlab, seedObservation, withRaw } from "../../../tests/helpers/db-copy-fixture.js";
import { openTestPort, useEmptyPostgres } from "../../../tests/helpers/postgres.js";
import { queryOne } from "../port/db-port.js";
import type { DbPort } from "../port/types.js";
import { COPY_URL_ENV, runDbCopyTool } from "./copy-tool.js";

describe("db copy tool against Postgres", () => {
  const database = useEmptyPostgres();
  let dir: string;
  let source: string;
  let port: DbPort;
  const env = () => ({ [COPY_URL_ENV]: database.url });
  const run = (args: string[]) => runDbCopyTool(args, { env: env(), refusedAccounts: [] });

  beforeAll(async () => {
    dir = copyTempDir();
    source = await createStoreFile("concordia", join(dir, "concordia.db"));
    seedConcordia(source);
    port = await openTestPort(database.url);
  });
  afterAll(async () => {
    await port?.close();
  });

  const count = async (table: string) => Number((await queryOne<{ n: number }>(port, `SELECT count(*) AS n FROM ${table}`))!.n);

  it("refuses the pg-test account unless told otherwise", async () => {
    await expect(runDbCopyTool(["copy", "--store", "concordia", "--db", source, "--target-database", database.name, "--dry-run"], { env: env() }))
      .rejects.toThrow(/pg-test account/);
  });

  it("refuses a source with a NUL character and writes no rows", async () => {
    const dirty = await createStoreFile("concordia", join(dir, "dirty.db"));
    seedConcordia(dirty);
    withRaw(dirty, (db) => db.prepare("UPDATE session_messages SET content = CAST(? AS TEXT) WHERE id = 1").run(Buffer.from("a\u0000b")));
    const { result, ok } = await run(["copy", "--store", "concordia", "--db", dirty, "--target-database", database.name, "--service-stopped"]);
    expect(ok).toBe(false);
    expect(result.outcome).toBe("refused_source_issues");
    expect(await count("session_messages")).toBe(0);
  });

  it("rolls back a dry run and puts the sequences back", async () => {
    const before = await queryOne(port, "SELECT last_value, is_called FROM session_messages_id_seq");
    const { result, ok } = await run(["copy", "--store", "concordia", "--db", source, "--target-database", database.name, "--dry-run"]);
    expect(ok).toBe(true);
    expect(result.outcome).toBe("dry_run_rolled_back");
    expect(await count("session_messages")).toBe(0);
    expect(await queryOne(port, "SELECT last_value, is_called FROM session_messages_id_seq")).toEqual(before);
  });

  it("copies, sets the IDENTITY sequences, and refuses to copy twice", async () => {
    const { result, ok } = await run(["copy", "--store", "concordia", "--db", source, "--target-database", database.name, "--service-stopped"]);
    expect(ok).toBe(true);
    expect(result.outcome).toBe("copied");
    expect(await count("session_messages")).toBe(3);
    expect(await queryOne(port, "SELECT nextval('session_messages_id_seq') AS next")).toEqual({ next: 10 });
    expect(await queryOne(port, "SELECT max(rowid) AS top FROM auto_loop_activity")).toEqual({ top: 7 });
    expect(await queryOne(port, "SELECT value FROM schema_meta WHERE key = 'admin.example'")).toEqual({ value: "on" });
    expect(await queryOne(port, "SELECT value FROM schema_meta WHERE key = 'retention.last_success_at'")).toBeNull();
    await expect(run(["copy", "--store", "concordia", "--db", source, "--target-database", database.name, "--service-stopped"]))
      .rejects.toThrow(/target_not_empty/);
  });

  it("verifies with normalized JSON even after Postgres rewrites the key order", async () => {
    // nextval を 1 回使ったので、 採番は写す元より 1 進んでいる。 戻してから比べる。
    await port.query("SELECT setval('session_messages_id_seq', 10, false)");
    await port.exec("UPDATE session_messages SET metadata = (metadata::jsonb)::text WHERE id = 1");
    const { result, ok } = await run(["verify", "--store", "concordia", "--db", source, "--target-database", database.name]);
    expect((result.verification as { mismatches: unknown[] }).mismatches).toEqual([]);
    expect(ok).toBe(true);
  });

  it("reverses into a new SQLite file and removes the file after a dry run", async () => {
    const dry = join(dir, "dry.db");
    const dryRun = await run(["reverse", "--store", "concordia", "--out", dry, "--source-database", database.name, "--dry-run"]);
    expect(dryRun.result.outcome).toBe("dry_run_rolled_back");
    expect(existsSync(dry)).toBe(false);
    const out = join(dir, "reversed.db");
    const reversed = await run(["reverse", "--store", "concordia", "--out", out, "--source-database", database.name, "--service-stopped"]);
    expect(reversed.ok).toBe(true);
    withRaw(out, (db) => {
      expect(db.prepare("SELECT count(*) AS n FROM session_messages").get()).toEqual({ n: 3 });
      expect(db.prepare("SELECT seq FROM sqlite_sequence WHERE name = 'session_messages'").get()).toEqual({ seq: 9 });
    });
    const verified = await run(["verify", "--store", "concordia", "--db", out, "--target-database", database.name]);
    expect(verified.ok).toBe(true);
  });

  it("copies the side stores into their own schemas (bytea and timestamptz)", async () => {
    const observation = await createStoreFile("cloud_observation", join(dir, "observations.sqlite"));
    seedObservation(observation);
    expect((await run(["copy", "--store", "cloud_observation", "--db", observation, "--target-database", database.name, "--service-stopped"])).ok).toBe(true);
    const glab = await createStoreFile("glab_unity_hub", join(dir, "glab-unity-hub.sqlite"));
    seedGlab(glab);
    expect((await run(["copy", "--store", "glab_unity_hub", "--db", glab, "--target-database", database.name, "--service-stopped"])).ok).toBe(true);
    expect(await queryOne(port, "SELECT bytes FROM cc_cloud_observation.observation_previews")).toEqual({ bytes: Buffer.from([0, 1, 2, 255]) });
    expect(await queryOne(port, "SELECT pg_typeof(created_at)::text AS type, created_at FROM cc_glab_unity_hub.glab_unity_tokens"))
      .toEqual({ type: "timestamp with time zone", created_at: "2026-12-01T00:00:00.000Z" });
    expect((await run(["verify", "--store", "glab_unity_hub", "--db", glab, "--target-database", database.name])).ok).toBe(true);
  });
});
