import { describe, expect, it } from "vitest";
import { join } from "node:path";
import {
  consultClaudeConfigDir,
  consultPersonalDataDir,
  consultRoleWorkspace,
  isInConsultWorkspace,
  isProjectlessConsultDepartment,
} from "./projectless-consult.js";

const readOnly = { work_mode: "read-only", archived_at: null };

describe("isProjectlessConsultDepartment", () => {
  it("担当プロジェクトが無く読み取り専用のユースケースなら true", () => {
    expect(isProjectlessConsultDepartment({ projects: [], useCase: readOnly })).toBe(true);
  });

  it("担当プロジェクトがあれば false", () => {
    expect(isProjectlessConsultDepartment({ projects: ["Concordia"], useCase: readOnly })).toBe(false);
  });

  it("編集可のユースケース・ユースケース無し・廃止済みは false", () => {
    expect(isProjectlessConsultDepartment({ projects: [], useCase: { work_mode: "edit", archived_at: null } })).toBe(false);
    expect(isProjectlessConsultDepartment({ projects: [], useCase: null })).toBe(false);
    expect(isProjectlessConsultDepartment({ projects: [], useCase: { work_mode: "read-only", archived_at: 1 } })).toBe(false);
  });
});

describe("consultRoleWorkspace / consultPersonalDataDir", () => {
  it("役職ごとのフォルダを root 直下に置き、 読めない役職は general", () => {
    expect(consultRoleWorkspace("/srv/consult", "サウンドクリエイター")).toBe(join("/srv/consult", "sound"));
    expect(consultRoleWorkspace("/srv/consult", "エンジニア")).toBe(join("/srv/consult", "engineer"));
    expect(consultRoleWorkspace("/srv/consult", null)).toBe(join("/srv/consult", "general"));
  });

  it("相談者のデータは役職フォルダの下の Discord の個人 ID のフォルダ。 数字以外の ID はパスにしない", () => {
    expect(consultPersonalDataDir(join("/srv/consult", "sound"), "123456789012345678"))
      .toBe(join("/srv/consult", "sound", "123456789012345678"));
    expect(consultPersonalDataDir("/srv/consult/sound", "../../etc")).toBeNull();
    expect(consultPersonalDataDir("/srv/consult/sound", null)).toBeNull();
  });
});

describe("isInConsultWorkspace", () => {
  it("相談用ディレクトリの中 (役職フォルダ・データフォルダ) だけを相談セッションとみなす", () => {
    expect(isInConsultWorkspace("E:\\Document\\Consult\\sound", "E:/Document/Consult")).toBe(true);
    expect(isInConsultWorkspace("e:/document/consult/engineer/123456789012345678", "E:\\Document\\Consult\\")).toBe(true);
    expect(isInConsultWorkspace("E:/Document/ConsultX/sound", "E:/Document/Consult")).toBe(false);
    expect(isInConsultWorkspace("E:/Document/Ars/Concordia", "E:/Document/Consult")).toBe(false);
    expect(isInConsultWorkspace(null, "E:/Document/Consult")).toBe(false);
    expect(isInConsultWorkspace("E:/Document/Consult/sound", undefined)).toBe(false);
  });
});

describe("consultClaudeConfigDir", () => {
  it("相談専用の設定フォルダは置き場所の直下", () => {
    expect(consultClaudeConfigDir("/srv/consult")).toBe(join("/srv/consult", ".claude-config"));
  });
});
