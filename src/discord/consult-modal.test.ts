import { describe, expect, it } from "vitest";
import {
  buildConsultApprovalRow,
  buildConsultModal,
  isConsultCustomId,
  parseConsultApproval,
  readConsultModal,
} from "./consult-modal.js";

describe("consult modal", () => {
  it("asks the four intake items and pre-fills level and role from the requester notes", () => {
    const modal = buildConsultModal({
      departmentId: "dept_qa",
      departmentName: "技術相談課",
      defaults: { skill_level: "中級", role_title: "エンジニア" },
    }).toJSON();
    expect(modal.custom_id).toBe("consult:modal:dept_qa");
    expect(modal.title).toBe("技術相談課へのプライベート相談");
    const inputs = modal.components.map((row) => (row as unknown as { components: Array<Record<string, unknown>> }).components[0]!);
    expect(inputs.map((input) => input.custom_id)).toEqual(["topic", "skill_level", "profile_url", "role_title", "purpose"]);
    // 技術レベルは公開ページからも決まるので、 欄は空でもよい (SPEC-CONSULT-SKILL-SOURCE)。
    expect(inputs.map((input) => input.required)).toEqual([true, false, false, true, false]);
    expect(inputs[1]).toMatchObject({ value: "中級" });
    expect(inputs[3]).toMatchObject({ value: "エンジニア" });
  });

  it("drops the role input when the Discord roles decide it, and never pre-fills a stored sentence", () => {
    const inputsOf = (input: Parameters<typeof buildConsultModal>[0]) => buildConsultModal(input).toJSON().components
      .map((row) => (row as unknown as { components: Array<Record<string, unknown>> }).components[0]!);
    const known = inputsOf({ departmentId: "d", departmentName: "技術相談課", roleFromDiscord: "プランナー" });
    expect(known.map((input) => input.custom_id)).toEqual(["topic", "skill_level", "profile_url", "purpose"]);
    const stored = inputsOf({
      departmentId: "d", departmentName: "技術相談課", defaults: { role_title: "プランナーって書いてるだろよく見ろ" },
    });
    expect(stored.find((input) => input.custom_id === "role_title")).toMatchObject({ value: "プランナー" });
  });

  it("reads a submission and tolerates an absent optional purpose", () => {
    const values: Record<string, string> = { topic: " 集約の切り方 ", skill_level: "初級", role_title: "学生" };
    const read = readConsultModal({
      customId: "consult:modal:dept_qa",
      fields: {
        getTextInputValue: (id: string) => {
          if (!(id in values)) throw new Error("missing field");
          return values[id]!;
        },
      },
    });
    expect(read).toEqual({
      departmentId: "dept_qa",
      profileUrl: "",
      intake: { topic: "集約の切り方", skill_level: "初級", role_title: "学生", purpose: "" },
    });
    expect(readConsultModal({ customId: "qothm:1", fields: { getTextInputValue: () => "" } })).toBeNull();
  });

  it("fills the assessed level and stops asking for a public page (SPEC-CONSULT-SKILL-SOURCE)", () => {
    const inputsOf = (defaults: Parameters<typeof buildConsultModal>[0]["defaults"]) => buildConsultModal({
      departmentId: "d", departmentName: "技術相談課", defaults,
    }).toJSON().components.map((row) => (row as unknown as { components: Array<Record<string, unknown>> }).components[0]!);
    const assessed = inputsOf({ skill_level: "上級", assessed_level: "中級", profile_url: "https://github.com/someone" });
    expect(assessed.map((input) => input.custom_id)).not.toContain("profile_url");
    expect(assessed[1]).toMatchObject({ custom_id: "skill_level", value: "中級" });
    const registered = inputsOf({ profile_url: "https://github.com/someone" });
    expect(registered.find((input) => input.custom_id === "profile_url")).toMatchObject({ value: "https://github.com/someone" });
    expect(registered).toHaveLength(5);
  });

  it("round-trips the approval button id", () => {
    const row = buildConsultApprovalRow("pc_1").toJSON();
    const customId = (row.components[0] as { custom_id: string }).custom_id;
    expect(isConsultCustomId(customId)).toBe(true);
    expect(parseConsultApproval(customId)).toBe("pc_1");
    expect(parseConsultApproval("consult:modal:x")).toBeNull();
  });
});
