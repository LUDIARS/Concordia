import { describe, expect, it } from "vitest";
import {
  CONSULT_ROLE_FOLDERS,
  CONSULT_ROLE_TITLES,
  consultRoleFolder,
  findConsultRoleWord,
} from "./consult-role.js";

describe("findConsultRoleWord", () => {
  it("文の中の役職語だけを取り出す (SPEC-CONSULT-ROLE-SOURCE)", () => {
    expect(findConsultRoleWord("プランナーって書いてるだろよく見ろポンコツロボット")?.title).toBe("プランナー");
    expect(findConsultRoleWord("サウンドデザイナーです")).toEqual({ title: "サウンドデザイナー", folder: "sound" });
    expect(findConsultRoleWord("ＵＩデザイナー")?.folder).toBe("designer");
    expect(findConsultRoleWord("Game Programmer")?.folder).toBe("engineer");
  });

  it("役職語が無い・複数の役職に割れる・打ち消されているときは読まない", () => {
    expect(findConsultRoleWord("よく見ろポンコツロボット")).toBeNull();
    expect(findConsultRoleWord("Smart start")).toBeNull();
    expect(findConsultRoleWord("プランナーとエンジニアの兼任")).toBeNull();
    expect(findConsultRoleWord("エンジニアではありません")).toBeNull();
    expect(findConsultRoleWord("エンジニアじゃなくてデザイナー")?.title).toBe("デザイナー");
    expect(findConsultRoleWord(null)).toBeNull();
  });

  it("立場の語 (学生・マネージャー) は職種の語があれば数えない", () => {
    expect(findConsultRoleWord("学生のプランナーです")?.title).toBe("プランナー");
    expect(findConsultRoleWord("学生です")?.title).toBe("学生");
  });

  it("代表名は同じ役職フォルダに読み戻せる", () => {
    for (const folder of CONSULT_ROLE_FOLDERS) {
      expect(consultRoleFolder(CONSULT_ROLE_TITLES[folder])).toBe(folder);
      expect(findConsultRoleWord(CONSULT_ROLE_TITLES[folder])?.folder).toBe(folder);
    }
  });
});

describe("consultRoleFolder", () => {
  it("役職を役職フォルダに読む", () => {
    expect(consultRoleFolder("エンジニア")).toBe("engineer");
    expect(consultRoleFolder("プログラマー")).toBe("engineer");
    expect(consultRoleFolder("企画")).toBe("planner");
    expect(consultRoleFolder("プランナー")).toBe("planner");
    expect(consultRoleFolder("UI デザイナー")).toBe("designer");
    expect(consultRoleFolder("サウンドクリエイター")).toBe("sound");
    expect(consultRoleFolder("コンポーザー")).toBe("sound");
  });

  it("重なる役職は上から順に当てる (サウンド → デザイナー → 企画 → エンジニア)", () => {
    expect(consultRoleFolder("Sound designer")).toBe("sound");
    expect(consultRoleFolder("アートディレクター")).toBe("designer");
  });

  it("読めない役職・未記入は general", () => {
    expect(consultRoleFolder("学生")).toBe("general");
    expect(consultRoleFolder("")).toBe("general");
    expect(consultRoleFolder(null)).toBe("general");
  });
});
