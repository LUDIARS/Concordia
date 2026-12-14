/**
 * 写しの道具の入口 (copy-tool.ts) の守りを確かめる (spec/feature/db-copy.md): 引数、 接続 URL (env だけ・DB の名前の
 * 突き合わせ・pg-test のロールとサービスの DB を断る・URL を文に出さない)、 保管庫の一覧、 scan、 サービスのコードから
 * 呼ばないこと。 Postgres に繋ぐ所は db-copy.pg.test.ts。
 */

import { readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join, relative, sep } from "node:path";
import { describe, expect, it } from "vitest";

import { copyTempDir, createStoreFile, seedConcordia, withRaw } from "../../../tests/helpers/db-copy-fixture.js";
import { COPY_URL_ENV, DbCopyToolError, formatDbCopyResult, parseDbCopyArgs, resolveCopyDatabase, runDbCopyTool } from "./copy-tool.js";

const WORK_URL = "postgres://copier:pw-sample@127.0.0.1:5432/cc_copy_work";

describe("db copy tool arguments", () => {
  it.each([
    [["scan", "--db", "x.db"], /--store is required/],
    [["scan", "--store", "nope", "--db", "x.db"], /Unknown store/],
    [["scan", "--store", "concordia"], /--db is required/],
    [["scan", "--store", "concordia", "--db", "x.db", "--target-database", "w"], /scan reads the SQLite file only/],
    [["copy", "--store", "concordia", "--db", "x.db", "--target-database", "w"], /--service-stopped, or pass --dry-run/],
    [["copy", "--store", "concordia", "--db", "x.db", "--target-database", "w", "--dry-run", "--service-stopped"], /not both/],
    [["copy", "--store", "concordia", "--db", "x.db", "--source-database", "w", "--dry-run"], /copy takes --target-database/],
    [["verify", "--store", "concordia", "--db", "x.db", "--target-database", "w", "--dry-run"], /does not write/],
    [["reverse", "--store", "concordia", "--db", "x.db", "--source-database", "w", "--dry-run"], /reverse needs --out/],
    [["stores", "--store", "concordia"], /stores takes no options/],
    [["drop"], /usage/],
  ])("refuses %j", (args, message) => {
    expect(() => parseDbCopyArgs(args)).toThrow(message);
  });

  it("accepts a dry run copy of a side store", () => {
    expect(parseDbCopyArgs(["copy", "--store", "cloud_observation", "--db", "obs.sqlite", "--target-database", "w", "--dry-run"]))
      .toMatchObject({ command: "copy", store: "cloud_observation", database: "w", dryRun: true, serviceStopped: false });
  });
});

describe("db copy tool connection URL", () => {
  const refuses = (env: Record<string, string>, name: string, message: RegExp) => {
    let caught: unknown = null;
    try {
      resolveCopyDatabase(env, name);
    } catch (error) {
      caught = error;
    }
    expect(caught).toBeInstanceOf(DbCopyToolError);
    expect((caught as Error).message).toMatch(message);
    expect((caught as Error).message).not.toContain("pw-sample");
  };

  it("reads the URL from env only and checks the database name", () => {
    refuses({}, "cc_copy_work", /is not set/);
    refuses({ [COPY_URL_ENV]: "not a url" }, "cc_copy_work", /not a valid URL/);
    refuses({ [COPY_URL_ENV]: "mysql://a:pw-sample@h/cc_copy_work" }, "cc_copy_work", /postgres:\/\//);
    refuses({ [COPY_URL_ENV]: WORK_URL }, "other", /different database/);
    const target = resolveCopyDatabase({ [COPY_URL_ENV]: WORK_URL }, "cc_copy_work");
    expect(JSON.stringify(target)).not.toContain("pw-sample");
    expect(String(target)).not.toContain("pw-sample");
  });

  it("refuses the pg-test account and the service's own database", () => {
    refuses({ [COPY_URL_ENV]: "postgres://ludiars_test:pw-sample@127.0.0.1/cc_copy_work" }, "cc_copy_work", /pg-test account/);
    refuses(
      { [COPY_URL_ENV]: WORK_URL, CONCORDIA_DATABASE_URL: "postgresql://service:other-pw@127.0.0.1/cc_copy_work" },
      "cc_copy_work",
      /service's own database/,
    );
    expect(() => resolveCopyDatabase(
      { [COPY_URL_ENV]: WORK_URL, CONCORDIA_DATABASE_URL: "postgres://service:other-pw@127.0.0.1/concordia" },
      "cc_copy_work",
    )).not.toThrow();
  });
});

describe("db copy tool commands", () => {
  it("lists the five stores, including the observation file outside the working directory", async () => {
    const { result, ok } = await runDbCopyTool(["stores"], { env: {} });
    expect(ok).toBe(true);
    const stores = result.stores as Array<{ name: string; location: string; writers: string[] }>;
    expect(stores.map((store) => store.name)).toEqual(["concordia", "cloud_observation", "cloud_aws", "cloud_colab", "glab_unity_hub"]);
    expect(stores[1]).toMatchObject({ location: expect.stringContaining("CONCORDIA_ARTIFACT_ROOT"), writers: expect.arrayContaining(["concordia-cloud-artifact"]) });
  });

  it("scans a SQLite file and reports problems without values", async () => {
    const dir = copyTempDir();
    const path = await createStoreFile("concordia", join(dir, "concordia.db"));
    seedConcordia(path);
    const clean = await runDbCopyTool(["scan", "--store", "concordia", "--db", path], { env: {} });
    expect(clean.ok).toBe(true);
    withRaw(path, (db) => db.prepare("UPDATE session_messages SET ts = 'zz-private' WHERE id = 1").run());
    const dirty = await runDbCopyTool(["scan", "--store", "concordia", "--db", path], { env: {} });
    expect(dirty.ok).toBe(false);
    expect(formatDbCopyResult(dirty.result)).toContain("issues.byCode.type_mismatch: 1");
    expect(formatDbCopyResult(dirty.result)).not.toContain("zz-private");
  });

  it("refuses a file that is not SQLite and an existing reverse output, before touching Postgres", async () => {
    const dir = copyTempDir();
    const text = join(dir, "plain.txt");
    writeFileSync(text, "hello world, not a database");
    await expect(runDbCopyTool(["scan", "--store", "concordia", "--db", text], { env: {} })).rejects.toThrow(/not a SQLite database/);
    const existing = await createStoreFile("concordia", join(dir, "existing.db"));
    await expect(runDbCopyTool(
      ["reverse", "--store", "concordia", "--out", existing, "--source-database", "cc_copy_work", "--dry-run"],
      { env: { [COPY_URL_ENV]: WORK_URL } },
    )).rejects.toThrow(/already exists/);
  });

  // src 全体を同期で読むので、 負荷の高い全体実行では既定の 5 秒を超えることがある (2026-12-13 に 5.3 秒で落ちた)。
  it("is not imported by the service code", { timeout: 30_000 }, () => {
    const root = join(__dirname, "..", "..");
    const offenders = (readdirSync(root, { recursive: true }) as string[])
      .filter((file) => /\.(ts|mts|js|mjs)$/.test(file) && !file.split(sep).join("/").startsWith("db/copy/"))
      .filter((file) => /from\s+["'][^"']*\/copy\/(copy-|row-|sqlite-copy|postgres-copy)/.test(readFileSync(join(root, file), "utf8")))
      .map((file) => relative(root, join(root, file)));
    expect(offenders).toEqual([]);
  });
});
