import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { RequesterProfilesRepo } from "./requester-profiles-repo.js";

const identity = { subsidiary_id: null, platform: "discord" as const, platform_user_id: "111" };

describe("RequesterProfilesRepo", () => {
  it("keeps human edits on later saves and leaves omitted fields as they are", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    expect(repo.find(identity)).toBeNull();
    repo.upsert(identity, { display_name: "ねこ", skill_level: "上級" }, 2);
    repo.upsert(identity, { notes: "メモ" }, 3);
    expect(repo.find(identity)).toMatchObject({ display_name: "ねこ", skill_level: "上級", notes: "メモ", updated_at: 3 });
  });

  it("keeps one row per company, platform and user", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.upsert(identity, { display_name: "a" });
    repo.upsert(identity, { display_name: "a" });
    repo.upsert({ ...identity, subsidiary_id: "glab" }, { display_name: "a" });
    expect(repo.list(null)).toHaveLength(1);
    expect(repo.list("glab")).toHaveLength(1);
  });

  it("keeps the role title as a separate default next to the skill level", () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    repo.upsert(identity, { skill_level: "中級", role_title: "エンジニア" }, 1);
    expect(repo.find(identity)).toMatchObject({ skill_level: "中級", role_title: "エンジニア" });
    repo.upsert(identity, { role_title: "マネージャー" }, 2);
    expect(repo.find(identity)).toMatchObject({ skill_level: "中級", role_title: "マネージャー" });
  });
});
