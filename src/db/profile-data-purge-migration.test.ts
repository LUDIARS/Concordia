import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { profileDataPurgeMigration } from "./profile-data-purge-migration.js";
import { applyMigrations } from "./schema.js";

function insertStaff(db: Database.Database, id: string, role: string, note: string): void {
  db.prepare(
    `INSERT INTO staff_members (platform, platform_user_id, role, note, first_seen_at, last_seen_at, updated_at)
     VALUES ('discord', ?, ?, ?, 1, 1, 1)`,
  ).run(id, role, note);
}

describe("profile-data-purge migration (173)", () => {
  it("自動登録とみなせる名簿行・participants 全行・技術レベル推定値を消し、 手で残した行は残す", () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    insertStaff(db, "100", "staff", "");
    insertStaff(db, "101", "staff", "外部協力者として登録");
    insertStaff(db, "102", "manager", "");
    insertStaff(db, "103", "executive", "");
    db.prepare(
      `INSERT INTO participants (platform, platform_user_id, display_name, canonical_name, first_seen_at, last_seen_at)
       VALUES ('discord', '100', 'A', 'a', 1, 1), ('slack', 'U1', 'B', 'b', 1, 1)`,
    ).run();
    db.prepare(
      `INSERT INTO requester_profiles (id, platform, platform_user_id, created_at, updated_at,
         github_url, assessed_level, assessment_basis, assessed_at, display_name)
       VALUES ('rp1', 'discord', '100', 1, 1, 'https://example.invalid/u', 'mid', 'basis', 5, 'keep')`,
    ).run();

    // applyMigrations で 173 まで当たっているので、 表だけ外してから up() をもう一度当てる。
    db.exec("DROP TABLE privacy_erasure_log");
    profileDataPurgeMigration.up(db);

    const staff = db.prepare("SELECT platform_user_id FROM staff_members ORDER BY platform_user_id").all();
    expect(staff).toEqual([{ platform_user_id: "101" }, { platform_user_id: "102" }, { platform_user_id: "103" }]);
    expect(db.prepare("SELECT COUNT(*) AS n FROM participants").get()).toEqual({ n: 0 });
    expect(db.prepare("SELECT COUNT(*) AS n FROM privacy_erasure_log").get()).toEqual({ n: 0 });
    expect(
      db.prepare("SELECT github_url, assessed_level, assessment_basis, assessed_at, display_name FROM requester_profiles").get(),
    ).toEqual({ github_url: "", assessed_level: "", assessment_basis: "", assessed_at: null, display_name: "keep" });
    db.close();
  });
});
