import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { SubsidiaryRepo } from "./subsidiary-repo.js";

describe("SubsidiaryRepo 関係プロジェクト", () => {
  const setup = () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    return { db, repo: new SubsidiaryRepo(testDbPort(db)) };
  };

  it("未設定は空、 設定は丸ごと置換される", async () => {
    const { db, repo } = setup();
    const sub = await repo.create({ name: "ditest", display_name: "DiTest" });

    expect(await repo.listProjects(sub.id)).toEqual([]);
    expect(await repo.setProjects(sub.id, ["Pagus", "Ludus"])).toEqual(["Ludus", "Pagus"]);
    expect(await repo.setProjects(sub.id, ["Ludus"])).toEqual(["Ludus"]);
    // 空配列は「未設定へ戻す」 (掲載ゼロ)。
    expect(await repo.setProjects(sub.id, [])).toEqual([]);
    db.close();
  });

  it("空白と重複を落として保存する", async () => {
    const { db, repo } = setup();
    const sub = await repo.create({ name: "ditest2", display_name: "DiTest2" });
    expect(await repo.setProjects(sub.id, [" Pagus ", "Pagus", "", "  "])).toEqual(["Pagus"]);
    db.close();
  });

  it("子会社を消すと関係プロジェクトも消える", async () => {
    const { db, repo } = setup();
    const sub = await repo.create({ name: "ditest3", display_name: "DiTest3" });
    await repo.setProjects(sub.id, ["Pagus"]);
    expect(await repo.delete(sub.id)).toBe(true);
    expect(await repo.listProjects(sub.id)).toEqual([]);
    db.close();
  });

  it("子会社ごとに独立している", async () => {
    const { db, repo } = setup();
    const a = await repo.create({ name: "sub-a", display_name: "A" });
    const b = await repo.create({ name: "sub-b", display_name: "B" });
    await repo.setProjects(a.id, ["Pagus"]);
    await repo.setProjects(b.id, ["Ludus"]);
    expect(await repo.listProjects(a.id)).toEqual(["Pagus"]);
    expect(await repo.listProjects(b.id)).toEqual(["Ludus"]);
    db.close();
  });

  it("project 名の変更時に所属を引き継ぎ、旧名を残さない", async () => {
    const { db, repo } = setup();
    const sub = await repo.create({ name: "sub-move", display_name: "Move" });
    const second = await repo.create({ name: "sub-move-2", display_name: "Move 2" });
    await repo.assignProjectToSubsidiaries("OldProject", [sub.id, second.id]);

    await repo.moveProjectAssignment("oldproject", "NewProject");

    expect(await repo.listProjects(sub.id)).toEqual(["NewProject"]);
    expect(await repo.listProjects(second.id)).toEqual(["NewProject"]);
    expect(await repo.listProjectAssignments()).toEqual(expect.arrayContaining([
      { subsidiary_id: sub.id, project: "NewProject" },
      { subsidiary_id: second.id, project: "NewProject" },
    ]));
    expect(await repo.listProjectAssignments()).toHaveLength(2);
    db.close();
  });
});
