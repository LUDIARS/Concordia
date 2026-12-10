/**
 * 写しの芯を SQLite → SQLite で確かめる (spec/feature/db-copy.md)。 Postgres との間は db-copy.pg.test.ts。
 * 写す元は合成した SQLite (tests/helpers/db-copy-fixture.ts)。
 */

import { join } from "node:path";
import { describe, expect, it } from "vitest";

import { copyTempDir, createStoreFile, seedConcordia, seedGlab, seedObservation, withRaw } from "../../../tests/helpers/db-copy-fixture.js";
import type { DbPort } from "../port/types.js";
import { copyStore, DbCopyError, scanStore, verifyStore } from "./copy-engine.js";
import { buildCopyPlan, type CopyPlan } from "./copy-plan.js";
import { openMigratedSqlite, openSqliteReadOnly, openSqliteWritable, type CopyStoreName } from "./copy-stores.js";

async function withStore<T>(
  store: CopyStoreName,
  sourcePath: string,
  targetPath: string,
  run: (ports: { plan: CopyPlan; canonical: DbPort; source: DbPort; target: DbPort }) => Promise<T>,
): Promise<T> {
  const canonical = await openMigratedSqlite(store, ":memory:");
  const source = openSqliteReadOnly(sourcePath);
  const target = openSqliteWritable(targetPath);
  try {
    return await run({ plan: buildCopyPlan(store, canonical), canonical, source, target });
  } finally {
    await target.close();
    await source.close();
    await canonical.close();
  }
}

async function prepared(store: CopyStoreName, seed: (path: string) => void): Promise<{ source: string; target: string }> {
  const dir = copyTempDir();
  const source = await createStoreFile(store, join(dir, "source.sqlite"));
  const target = await createStoreFile(store, join(dir, "target.sqlite"));
  seed(source);
  return { source, target };
}

// 1 件ごとに台帳の migration を全部当てた DB を何度も開くので、 審査の負荷では既定の 5 秒を超えることがある。
describe("db copy engine (SQLite to SQLite)", { timeout: 30_000 }, () => {
  it("copies every table, keeps rowid and AUTOINCREMENT counters, and verifies by normalized digests", async () => {
    const paths = await prepared("concordia", seedConcordia);
    const result = await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }));
    expect(result.issues.total).toBe(0);
    expect(result.outcome).toBe("copied");
    expect(result.discardTarget).toBe(false);
    expect(result.verification?.ok).toBe(true);
    expect(result.verification?.counters.session_messages).toMatchObject({ source: 10, target: 10, strict: true, match: true });
    expect(result.source.tables.session_messages?.rows).toBe(3);

    withRaw(paths.target, (db) => {
      expect(db.prepare("SELECT rowid AS r, reference FROM auto_loop_activity ORDER BY rowid").all()).toEqual([
        { r: 3, reference: "r-1" },
        { r: 7, reference: "r-2" },
      ]);
      expect(db.prepare("SELECT seq FROM sqlite_sequence WHERE name = 'session_messages'").get()).toEqual({ seq: 9 });
      // 台帳の版と掃除の印は写さない。 ほかの設定の鍵は写す。
      const meta = Object.fromEntries((db.prepare("SELECT key, value FROM schema_meta").all() as Array<{ key: string; value: string }>).map((row) => [row.key, row.value]));
      expect(meta["admin.example"]).toBe("on");
      expect(meta["retention.last_success_at"]).toBeUndefined();
      expect(db.prepare("SELECT failures, reason FROM autonomous_loop_breaker").all()).toEqual([{ failures: 3, reason: "seeded" }]);
    });

    const verified = await withStore("concordia", paths.source, paths.target, ({ plan, source, target }) => verifyStore({ plan, source, target }));
    expect(verified.verification.ok).toBe(true);
  });

  it("treats JSON text with reordered keys as the same row", async () => {
    const paths = await prepared("concordia", seedConcordia);
    await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }));
    withRaw(paths.target, (db) => {
      db.prepare("UPDATE session_messages SET metadata = ? WHERE id = 1").run('{"a":[1,{"c":3,"d":4}],"b":2}');
    });
    const same = await withStore("concordia", paths.source, paths.target, ({ plan, source, target }) => verifyStore({ plan, source, target }));
    expect(same.verification.ok).toBe(true);

    withRaw(paths.target, (db) => db.prepare("UPDATE session_messages SET content = 'changed' WHERE id = 2").run());
    const drifted = await withStore("concordia", paths.source, paths.target, ({ plan, source, target }) => verifyStore({ plan, source, target }));
    expect(drifted.verification.ok).toBe(false);
    expect(drifted.verification.mismatches).toEqual([
      expect.objectContaining({ table: "session_messages", primaryKey: "2", code: "digest_differs" }),
    ]);
    expect(JSON.stringify(drifted)).not.toContain("changed");
  });

  it("checks a dry run fully and asks the caller to discard the SQLite target", async () => {
    const paths = await prepared("concordia", seedConcordia);
    const result = await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports, dryRun: true }));
    expect(result).toMatchObject({ outcome: "dry_run_rolled_back", committed: false, discardTarget: true });
    expect(result.verification?.ok).toBe(true);
    const copied = await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }).catch((error: unknown) => error));
    // 書きかけの写す先は空でないので、 そのまま使い回せない (道具は消してから作り直す)。
    expect(copied).toMatchObject({ code: "target_not_empty" });
  });

  it("refuses a target that already has rows", async () => {
    const paths = await prepared("concordia", seedConcordia);
    await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }));
    const second = withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }));
    await expect(second).rejects.toBeInstanceOf(DbCopyError);
    await expect(second).rejects.toMatchObject({ code: "target_not_empty" });
  });

  it("reports type, NUL, UTF-8, range and order problems by table, column, key and code only, and writes nothing", async () => {
    const paths = await prepared("concordia", (path) => {
      seedConcordia(path);
      withRaw(path, (db) => {
        db.prepare("UPDATE session_messages SET content = CAST(? AS TEXT) WHERE id = 1").run(Buffer.from("a\u0000zz-hidden", "utf8"));
        db.prepare("UPDATE session_messages SET ts = 'zz-not-a-number' WHERE id = 2").run();
        db.prepare("UPDATE session_messages SET content = CAST(X'C328' AS TEXT) WHERE id = 5").run();
        db.prepare("UPDATE rules_log SET ts = 9007199254740993").run();
        db.prepare("UPDATE major_inject_history SET parent_version_id = 2 WHERE version_id = 1").run();
        db.prepare("UPDATE major_inject_history SET parent_version_id = NULL WHERE version_id = 2").run();
      });
    });
    const result = await withStore("concordia", paths.source, paths.target, (ports) => copyStore({ ...ports }));
    expect(result.outcome).toBe("refused_source_issues");
    expect(result.issues.byCode).toEqual({
      nul_character: 1,
      type_mismatch: 1,
      invalid_utf8: 1,
      out_of_range: 1,
      self_reference_order: 1,
    });
    expect(result.issues.items).toContainEqual({ table: "session_messages", column: "content", primaryKey: "1", code: "nul_character" });
    expect(JSON.stringify(result)).not.toContain("zz-");
    withRaw(paths.target, (db) => expect(db.prepare("SELECT count(*) AS n FROM session_messages").get()).toEqual({ n: 0 }));
  });

  it("refuses a source whose migrations are behind or that has tables this build does not know, but ignores the decision log", async () => {
    const dir = copyTempDir();
    const source = await createStoreFile("concordia", join(dir, "source.sqlite"));
    withRaw(source, (db) => {
      db.exec("CREATE TABLE blackbox_rules (id TEXT PRIMARY KEY)");
      db.exec("CREATE TABLE leftover_table (id TEXT PRIMARY KEY)");
      db.prepare("DELETE FROM schema_migrations WHERE version = (SELECT max(version) FROM schema_migrations)").run();
    });
    const canonical = await openMigratedSqlite("concordia", ":memory:");
    const port = openSqliteReadOnly(source);
    try {
      const scan = await scanStore({ plan: buildCopyPlan("concordia", canonical), source: port });
      expect(scan.issues.byCode).toEqual({ unexpected_table: 1 });
      expect(scan.issues.items[0]).toMatchObject({ table: "leftover_table" });
    } finally {
      await port.close();
    }
    withRaw(source, (db) => db.exec("DROP TABLE leftover_table"));
    const again = openSqliteReadOnly(source);
    try {
      const scan = await scanStore({ plan: buildCopyPlan("concordia", canonical), source: again });
      expect(scan.issues.byCode).toEqual({ sqlite_migration_pending: 1 });
    } finally {
      await again.close();
      await canonical.close();
    }
  });

  it("copies a BLOB as bytes and refuses a GLab time that is not in the canonical form", async () => {
    const observation = await prepared("cloud_observation", seedObservation);
    const copied = await withStore("cloud_observation", observation.source, observation.target, (ports) => copyStore({ ...ports }));
    expect(copied.outcome).toBe("copied");
    withRaw(observation.target, (db) => {
      expect((db.prepare("SELECT bytes FROM observation_previews").get() as { bytes: Buffer }).bytes).toEqual(Buffer.from([0, 1, 2, 255]));
    });

    const good = await prepared("glab_unity_hub", (path) => seedGlab(path));
    expect((await withStore("glab_unity_hub", good.source, good.target, (ports) => copyStore({ ...ports }))).outcome).toBe("copied");
    const bad = await prepared("glab_unity_hub", (path) => seedGlab(path, { at: "2026-12-01 00:00:00" }));
    const refused = await withStore("glab_unity_hub", bad.source, bad.target, (ports) => copyStore({ ...ports }));
    expect(refused.outcome).toBe("refused_source_issues");
    expect(refused.issues.items).toEqual([{ table: "glab_unity_tokens", column: "created_at", primaryKey: "tok-1", code: "non_canonical_time" }]);
  });
});
