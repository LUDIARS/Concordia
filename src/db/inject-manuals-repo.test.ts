import { describe, it, expect, beforeEach } from "vitest";
import type Database from "better-sqlite3";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { INJECT_MANUAL_KINDS, InjectManualsRepo, isInjectManualKind } from "./inject-manuals-repo.js";
import { seedInjectManuals } from "../control/inject-manual-seed.js";
import { TASK_STATE_DB_RULE_SHORT } from "../taskflow/task-instructions.js";

describe("InjectManualsRepo", () => {
  let db: Database.Database;
  let repo: InjectManualsRepo;

  beforeEach(() => {
    db = makeTestDb();
    repo = new InjectManualsRepo(testDbPort(db));
  });

  it("upsert は新規行を作り、get で取り出せる", async () => {
    const row = await repo.upsert("実装", "実装の手順", 1000);
    expect(row).toEqual({ kind: "実装", content: "実装の手順", updated_at: 1000 });
    expect(await repo.get("実装")).toEqual(row);
  });

  it("upsert は既存行の content / updated_at を上書きする", async () => {
    await repo.upsert("レビュー", "v1", 1000);
    const row = await repo.upsert("レビュー", "v2", 2000);
    expect(row.content).toBe("v2");
    expect(row.updated_at).toBe(2000);
    // 行が増えていない (kind PK)
    expect(await repo.list()).toHaveLength(1);
  });

  it("get は未登録 kind に null を返す", async () => {
    expect(await repo.get("実装")).toBeNull();
  });

  it("list は kind の固定語彙順で返す", async () => {
    await repo.upsert("雑用", "z", 1);
    await repo.upsert("設計相談", "d", 1);
    await repo.upsert("レビュー", "r", 1);
    expect((await repo.list()).map((m) => m.kind)).toEqual(["設計相談", "レビュー", "雑用"]);
  });

  it("seed は全 kind を投入する (冪等)", async () => {
    await seedInjectManuals(repo);
    await seedInjectManuals(repo);
    const rows = await repo.list();
    expect(rows.map((m) => m.kind)).toEqual([...INJECT_MANUAL_KINDS]);
    for (const row of rows) expect(row.content.length).toBeGreaterThan(0);
  });

  it("seed は既存行の content を上書きしない (ユーザ編集尊重)", async () => {
    await seedInjectManuals(repo);
    await repo.upsert("レビュー", "ユーザが編集した内容", 9999);
    await seedInjectManuals(repo);
    const row = await repo.get("レビュー");
    expect(row?.content).toBe("ユーザが編集した内容");
    expect(row?.updated_at).toBe(9999);
  });

  it("isInjectManualKind は固定語彙のみ true", () => {
    for (const kind of INJECT_MANUAL_KINDS) expect(isInjectManualKind(kind)).toBe(true);
    expect(isInjectManualKind("実装2")).toBe(false);
    expect(isInjectManualKind("")).toBe(false);
  });
});

describe("実装マニュアルの進行状態ルール", () => {
  /**
   * migration 110 (taskflow-v3-actio-instructions) が既定行へ書き込むリテラル。
   * (migration 59 が書いた v2 文言を、 110 がこの v3 文言へ差し替える。)
   * 適用済み migration は書き換えられないので、 seed の既定値がここからずれると
   * 「新規 DB と稼働中 DB で既定文言が違う」 状態になる。 それを検出する。
   */
  const MIGRATED_DEFAULT =
    "作業ブランチを確定 → worktree を生成 → Actio にタスクを登録・参照 → 作業 → コミット → PR 作成まで行う。" +
    "タスク本文・状態は Actio が正本。Cc は参照と実行関連だけを保持し、タスクファイルを作成しない。" +
    "main/develop へ直コミットしない。PR 作成後は停止する。ユーザの明示指示がないテスト・マージ・オートマージは禁止。";

  it("seed の既定文言が migration 110 の書き込む文言と一致する", async () => {
    const repo = new InjectManualsRepo(testDbPort(makeTestDb()));
    await seedInjectManuals(repo);
    expect((await repo.get("実装"))?.content).toBe(MIGRATED_DEFAULT);
  });

  it("共有定数から組み立てられている (経路ごとに文言がずれない)", async () => {
    const repo = new InjectManualsRepo(testDbPort(makeTestDb()));
    await seedInjectManuals(repo);
    expect((await repo.get("実装"))?.content).toContain(TASK_STATE_DB_RULE_SHORT);
  });
});
