import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { ProjectCodeConflictError, ProjectCodesRepo } from "./project-codes-repo.js";
import { testDbPort } from "../../tests/helpers/db.js";

describe("ProjectCodesRepo", () => {
  it("starts empty and registers the same mapping idempotently", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new ProjectCodesRepo(testDbPort(db));
    expect(repo.list()).toEqual([]);
    const input = {
      code: "MN",
      project: "BetaGame",
      repoPath: "C:/repos/BetaGame",
      repoOrigin: "https://github.com/PartnerOrg/BetaGame.git",
      addedBy: "test",
    };
    expect((await repo.register(input)).created).toBe(true);
    expect((await repo.register(input)).created).toBe(false);
    db.close();
  });

  it("keeps codes case-sensitive and rejects project reuse", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new ProjectCodesRepo(testDbPort(db));
    await repo.register({
      code: "MN",
      project: "BetaGame",
      repoPath: "C:/repos/BetaGame",
      repoOrigin: "https://github.com/PartnerOrg/BetaGame.git",
      addedBy: "test",
    });
    expect(repo.findByCode("mn")).toBeNull();
    await expect(repo.register({
      code: "Other",
      project: "betagame",
      repoPath: "E:/other",
      repoOrigin: "https://example.test/other.git",
      addedBy: "test",
    })).rejects.toThrow(ProjectCodeConflictError);
    db.close();
  });

  it("claims a repository once even when the separators differ", async () => {
    // repo_path の UNIQUE は COLLATE NOCASE で、 区切りの違いまでは畳んでくれない。
    // 正規化せずに保存していた頃は、 同じ repository を `\` 表記で登録し直すと
    // assertUnclaimed を素通りして 2 つ目の code が生えた。
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new ProjectCodesRepo(testDbPort(db));
    await repo.register({
      code: "MN",
      project: "BetaGame",
      repoPath: "C:/repos/BetaGame",
      repoOrigin: null,
      addedBy: "test",
    });
    await expect(repo.register({
      code: "MN2",
      project: "BetaGameAlias",
      repoPath: "C:\\repos\\BetaGame\\",
      repoOrigin: null,
      addedBy: "test",
    })).rejects.toThrow(ProjectCodeConflictError);
    db.close();
  });

  it("stores the real path casing so it stays usable as a spawn cwd", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new ProjectCodesRepo(testDbPort(db));
    const { row } = await repo.register({
      code: "MN",
      project: "BetaGame",
      repoPath: "C:\\repos\\BetaGame",
      repoOrigin: null,
      addedBy: "test",
    });
    expect(row.repo_path).toBe("C:/repos/BetaGame");
    db.close();
  });
});

describe("ProjectCodesRepo update/remove", () => {
  async function seeded() {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new ProjectCodesRepo(testDbPort(db));
    await repo.register({
      code: "MN",
      project: "BetaGame",
      repoPath: "C:/repos/BetaGame",
      repoOrigin: "https://github.com/PartnerOrg/BetaGame.git",
      addedBy: "test",
    });
    await repo.register({
      code: "Cc",
      project: "Concordia",
      repoPath: "E:/Document/Ars/Concordia",
      repoOrigin: "https://github.com/LUDIARS/Concordia.git",
      addedBy: "test",
    });
    return { db, repo };
  }

  it("updates fields in place and supports code rename", async () => {
    const { db, repo } = await seeded();
    const row = await repo.update("MN", { code: "Mk", repoOrigin: null });
    expect(row).toMatchObject({ code: "Mk", project: "BetaGame", repo_origin: null });
    expect(repo.findByCode("MN")).toBeNull();
    db.close();
  });

  it("keeps its own values out of conflict checks but rejects taking another row's", async () => {
    const { db, repo } = await seeded();
    // 自分自身の現値をそのまま渡しても衝突にしない。
    expect(await repo.update("MN", { project: "BetaGame" })).toMatchObject({ code: "MN" });
    await expect(repo.update("MN", { project: "Concordia" })).rejects.toThrow(ProjectCodeConflictError);
    await expect(repo.update("MN", { code: "Cc" })).rejects.toThrow(ProjectCodeConflictError);
    db.close();
  });

  it("normalizes repo_path separators on update and removes rows", async () => {
    const { db, repo } = await seeded();
    const row = await repo.update("MN", { repoPath: "C:\\repos\\BetaGame2" });
    expect(row?.repo_path).toBe("C:/repos/BetaGame2");
    expect(await repo.remove("MN")).toBe(true);
    expect(await repo.remove("MN")).toBe(false);
    db.close();
  });

  it("finds a registered repo origin across URL notation and letter case", async () => {
    const { db, repo } = await seeded();
    expect(repo.findByRepoOrigin("ludiars/concordia")).toMatchObject({ code: "Cc" });
    expect(repo.findByRepoOrigin("git@github.com:LUDIARS/Concordia.git"))
      .toMatchObject({ code: "Cc" });
    expect(repo.findByRepoOrigin("LUDIARS/not-registered")).toBeNull();
    db.close();
  });

  it("stores deploy and release notification settings independently", async () => {
    const { db, repo } = await seeded();
    const off = JSON.stringify({ enabled: false, hq: false, subsidiary_scope: "none", subsidiary_ids: [] });
    const hqOnly = JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "none", subsidiary_ids: [] });
    expect(repo.findByCode("Cc")).toMatchObject({ deploy_notification: null, release_notification: null });
    expect(await repo.update("Cc", { deployNotification: off })).toMatchObject({ deploy_notification: off, release_notification: null });
    expect(await repo.update("Cc", { releaseNotification: hqOnly, domainReview: false }))
      .toMatchObject({ deploy_notification: off, release_notification: hqOnly });
    db.close();
  });

  it("answers reads synchronously from a snapshot that follows its own writes and refreshes for other processes", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const writer = new ProjectCodesRepo(testDbPort(db));
    const reader = new ProjectCodesRepo(testDbPort(db));
    await Promise.all([writer.ready, reader.ready]);
    await writer.register({ code: "MN", project: "BetaGame", repoPath: "C:/repos/BetaGame", repoOrigin: null, addedBy: "test" });
    // 書いた側はコミットの直後から返す。別のインスタンス (別のプロセス) は読み直すまで前の写しのまま。
    expect(writer.findByCode("MN")).toMatchObject({ project: "BetaGame" });
    expect(reader.findByCode("MN")).toBeNull();
    await reader.refresh();
    expect(reader.findByRepoPath("C:/repos/BetaGame-feat")).toMatchObject({ code: "MN" });
    await writer.update("MN", { code: "Mk" });
    await reader.refresh();
    expect(reader.renamedFrom().get("Mk")).toEqual(["MN"]);
    db.close();
  });
});
