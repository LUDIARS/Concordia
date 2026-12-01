import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { RequesterProfilesRepo } from "./requester-profiles-repo.js";

const identity = { subsidiary_id: null, platform: "discord" as const, platform_user_id: "111" };

describe("RequesterProfilesRepo", () => {
  it("creates an empty row for a new requester and keeps human edits on later posts", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    expect(repo.ensure(identity, "neco", 1)).toMatchObject({ display_name: "neco", skill_level: "", created_at: 1 });
    repo.upsert(identity, { display_name: "ねこ", skill_level: "上級" }, 2);
    expect(repo.ensure(identity, "neco-renamed", 3)).toMatchObject({ display_name: "ねこ", skill_level: "上級", updated_at: 2 });
  });

  it("fills an empty display name without touching other fields", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.upsert(identity, { notes: "メモ" }, 1);
    expect(repo.ensure(identity, "neco", 2)).toMatchObject({ display_name: "neco", notes: "メモ" });
  });

  it("keeps one row per company, platform and user", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.ensure(identity, "a");
    repo.ensure(identity, "a");
    repo.ensure({ ...identity, subsidiary_id: "glab" }, "a");
    expect(repo.list(null)).toHaveLength(1);
    expect(repo.list("glab")).toHaveLength(1);
  });

  it("drops a judgement when its public page is replaced, and keeps an imported one when a page is added", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    const imported = repo.upsert(identity, {
      assessed_level: "中級", assessment_basis: "記述を基準に当てた", assessment_source: "report",
    }, 5);
    expect(imported.assessed_at).toBe(5);
    expect(repo.upsert(identity, { github_url: "https://github.com/a" }, 6))
      .toMatchObject({ assessed_level: "中級", assessed_at: 5 });
    expect(repo.upsert(identity, { github_url: "https://github.com/a", notes: "x" }, 7))
      .toMatchObject({ assessed_level: "中級", assessed_at: 5 });
    expect(repo.upsert(identity, { github_url: "https://github.com/b" }, 8))
      .toMatchObject({ assessed_level: "", assessment_basis: "", assessment_source: "", assessed_at: null });
  });

  it("re-reads when a page is added after a withheld judgement", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.upsert(identity, { github_url: "https://github.com/a" }, 1);
    repo.upsert(identity, { assessed_level: "", assessment_basis: "材料不足", assessment_source: "public_code" }, 2);
    expect(repo.upsert(identity, { portfolio_url: "https://example.com/" }, 3).assessed_at).toBeNull();
  });

  it("keeps the role title as a separate default next to the skill level", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.upsert(identity, { skill_level: "中級", role_title: "エンジニア" }, 1);
    expect(repo.find(identity)).toMatchObject({ skill_level: "中級", role_title: "エンジニア" });
    repo.upsert(identity, { role_title: "マネージャー" }, 2);
    expect(repo.find(identity)).toMatchObject({ skill_level: "中級", role_title: "マネージャー" });
  });
});
