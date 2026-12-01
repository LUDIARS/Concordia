/**
 * 相談者の役職を Discord のロールから決める (spec/feature/tech-consultation.md §3.1)。
 */
import { describe, expect, it } from "vitest";
import {
  consultModalIntake,
  consultRoleTitleOfMember,
  consultRoleUnreadableMessage,
  departmentConsultRoles,
} from "./consult-discord-role.js";

const GUILD = "100000";

function member(roles: Array<{ id?: string; name: string; managed?: boolean }>) {
  const rows = roles.map((role, index) => ({ id: `r${index}`, ...role }));
  return { guild: { id: GUILD }, roles: { cache: new Map(rows.map((role) => [role.id, role])) } };
}

const intake = (role_title: string) => ({ topic: "集約の切り方", skill_level: "中級", role_title, purpose: "判断材料" });

describe("consultRoleTitleOfMember", () => {
  it("対応が空ならロール名の役職語から読む", () => {
    expect(consultRoleTitleOfMember(member([{ name: "2026 プランナー" }, { name: "参加者" }]), [])).toBe("プランナー");
  });

  it("対応表があれば表のロール名だけを見る", () => {
    const mappings = [{ role: "ゲーム班A", folder: "engineer" as const }];
    expect(consultRoleTitleOfMember(member([{ name: "ゲーム班a" }, { name: "プランナー" }]), mappings)).toBe("エンジニア");
    expect(consultRoleTitleOfMember(member([{ name: "プランナー" }]), mappings)).toBeNull();
  });

  it("立場のロール (学生など) は職種のロールがあれば数えない", () => {
    expect(consultRoleTitleOfMember(member([{ name: "学生" }, { name: "デザイナー" }]), [])).toBe("デザイナー");
    expect(consultRoleTitleOfMember(member([{ name: "学生" }]), [])).toBe("その他");
  });

  it("役職フォルダが 2 種類に割れるときと 0 件のときは決めない", () => {
    expect(consultRoleTitleOfMember(member([{ name: "プランナー" }, { name: "デザイナー" }]), [])).toBeNull();
    expect(consultRoleTitleOfMember(member([{ name: "参加者" }, { name: "Smart" }]), [])).toBeNull();
  });

  it("@everyone と連携アプリのロールは見ない", () => {
    const roles = [{ id: GUILD, name: "開発" }, { name: "サウンド", managed: true }, { name: "デザイナー" }];
    expect(consultRoleTitleOfMember(member(roles), [])).toBe("デザイナー");
  });

  it("ロール id の配列しか無い形と、 対応表が読めない部署では決めない", () => {
    expect(consultRoleTitleOfMember({ roles: ["1", "2"] }, [])).toBeNull();
    expect(consultRoleTitleOfMember(member([{ name: "プランナー" }]), null)).toBeNull();
  });
});

describe("departmentConsultRoles", () => {
  it("部署の設定の consult_roles を読み、 壊れた設定は null", () => {
    expect(departmentConsultRoles({ settings_json: "{}" })).toEqual([]);
    expect(departmentConsultRoles({ settings_json: JSON.stringify({ consult_roles: [{ role: "作曲班", folder: "sound" }] }) }))
      .toEqual([{ role: "作曲班", folder: "sound" }]);
    expect(departmentConsultRoles({ settings_json: JSON.stringify({ consult_roles: [{ role: "x", folder: "boss" }] }) }))
      .toBeNull();
    expect(departmentConsultRoles(null)).toBeNull();
  });
});

describe("consultModalIntake", () => {
  it("ロールから決まれば入力より優先する", () => {
    expect(consultModalIntake(intake(""), "サウンド")?.role_title).toBe("サウンド");
  });

  it("入力欄は役職語だけを受け取り、 読めなければ受け付けない", () => {
    expect(consultModalIntake(intake("プランナーって書いてるだろよく見ろ"), null)?.role_title).toBe("プランナー");
    expect(consultModalIntake(intake("ロボット"), null)).toBeNull();
  });

  it("返事には書いた内容を添える", () => {
    const message = consultRoleUnreadableMessage(intake("ロボット"));
    expect(message).toContain("その他");
    expect(message).toContain("知りたいこと: 集約の切り方");
    expect(message).toContain("目的: 判断材料");
  });
});
