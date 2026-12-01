import { describe, expect, it } from "vitest";
import {
  buildConsultIntakeQuestion,
  consultIntakeReplyBlock,
  consultProfileUrls,
  isConsultIntakeComplete,
  MAX_CONSULT_INTAKE_FIELD_CHARS,
  normalizeConsultIntake,
  resolveConsultIntake,
} from "./intake.js";

describe("resolveConsultIntake", () => {
  it("reads labelled lines and treats the post title as the topic when no topic label is given", () => {
    const resolved = resolveConsultIntake({
      title: "DDD って何が良いの",
      body: "技術レベル: 初級\n役職: エンジニア\n目的: 設計の参考にしたい",
    });
    expect(resolved.intake).toEqual({
      topic: "DDD って何が良いの",
      skill_level: "初級",
      role_title: "エンジニア",
      purpose: "設計の参考にしたい",
    });
    expect(resolved.missing).toEqual([]);
    expect(resolved.asked).toBe(false);
  });

  it("asks for the missing required fields and the purpose once", () => {
    const resolved = resolveConsultIntake({ title: "集約の切り方", body: "境界がよく分からない" });
    expect(resolved.missing).toEqual(["skill_level", "role_title", "purpose"]);
  });

  it("fills skill level and role from the requester defaults and says so in the question", () => {
    const resolved = resolveConsultIntake({
      title: "集約の切り方",
      body: "境界がよく分からない",
      defaults: { skill_level: "中級", role_title: "エンジニア" },
    });
    expect(resolved.intake.skill_level).toBe("中級");
    expect(resolved.missing).toEqual(["purpose"]);
    expect(resolved.fromDefaults).toEqual(["skill_level", "role_title"]);
    const question = buildConsultIntakeQuestion(resolved);
    expect(question).toContain("目的:");
    expect(question).not.toContain("技術レベル:");
    expect(question).toContain("技術レベル「中級」・役職「エンジニア」 として回答します");
  });

  it("assigns an unlabelled reply to the only open field", () => {
    const body = `境界がよく分からない\n\n${consultIntakeReplyBlock("設計レビューで説明したい")}`;
    const resolved = resolveConsultIntake({
      title: "集約の切り方",
      body,
      defaults: { skill_level: "中級", role_title: "エンジニア" },
    });
    expect(resolved.intake.purpose).toBe("設計レビューで説明したい");
    expect(resolved.intake.skill_level).toBe("中級");
    expect(resolved.missing).toEqual([]);
  });

  it("splits an unlabelled multi-field reply in question order", () => {
    const body = `境界がよく分からない\n${consultIntakeReplyBlock("初級、デザイナー、知りたいだけ")}`;
    const resolved = resolveConsultIntake({ title: "集約の切り方", body });
    expect(resolved.intake.skill_level).toBe("初級");
    expect(resolved.intake.role_title).toBe("デザイナー");
    expect(resolved.intake.purpose).toBe("知りたいだけ");
  });

  it("lets a labelled reply correct a default value", () => {
    const body = `x\n${consultIntakeReplyBlock("技術レベル: 上級\n目的: 知ること自体")}`;
    const resolved = resolveConsultIntake({
      title: "t",
      body,
      defaults: { skill_level: "中級", role_title: "エンジニア" },
    });
    expect(resolved.intake.skill_level).toBe("上級");
    expect(resolved.fromDefaults).toEqual(["role_title"]);
  });

  it("reads 「〜は」 labels in a one-line reply and lets them correct the profile role", () => {
    // 2026-10-03: 「技術レベルは初級 役職はデザイナー」が読めず、 役職がプロフィールのエンジニアのまま起動した。
    const body = `デザイン相談\n${consultIntakeReplyBlock("技術レベルは初級 役職はデザイナー")}`;
    const resolved = resolveConsultIntake({ title: "デザイン相談", body, defaults: { role_title: "エンジニア" } });
    expect(resolved.intake.skill_level).toBe("初級");
    expect(resolved.intake.role_title).toBe("デザイナー");
    expect(resolved.intake.purpose).toBe("");
    expect(resolved.fromDefaults).toEqual([]);
  });

  it("reads several 「項目: 値」 pairs on one line, separated by spaces or commas", () => {
    const body = `x\n${consultIntakeReplyBlock("技術レベル: 中級、役職: サウンド 目的: 実装の判断")}`;
    const resolved = resolveConsultIntake({ title: "t", body });
    expect(resolved.intake).toMatchObject({ skill_level: "中級", role_title: "サウンド", purpose: "実装の判断" });
  });

  it("does not read 「〜は」 in the original post as a label", () => {
    const resolved = resolveConsultIntake({ title: "t", body: "今のレベルは低いけど相談したい" });
    expect(resolved.intake.skill_level).toBe("");
  });

  it("does not ask for the purpose again once a reply has been received", () => {
    const body = `x\n${consultIntakeReplyBlock("技術レベル: 初級\n役職: 学生")}`;
    const resolved = resolveConsultIntake({ title: "t", body });
    expect(resolved.asked).toBe(true);
    expect(resolved.intake.purpose).toBe("");
    expect(resolved.missing).toEqual([]);
  });

  it("keeps asking for required fields that are still empty after a reply", () => {
    const body = `x\n${consultIntakeReplyBlock("技術レベル: 初級")}`;
    expect(resolveConsultIntake({ title: "t", body }).missing).toEqual(["role_title"]);
  });

  it("treats an echoed hint as empty", () => {
    const resolved = resolveConsultIntake({ title: "t", body: "役職: (例: エンジニア)" });
    expect(resolved.intake.role_title).toBe("");
  });
});

describe("役職の決め方 (SPEC-CONSULT-ROLE-SOURCE)", () => {
  const complaint = "プランナーって書いてるだろよく見ろポンコツロボット";

  it("ラベルの無い苦情の返信は役職語だけを役職にし、 目的にしない", () => {
    const body = `x\n${consultIntakeReplyBlock(complaint)}`;
    const resolved = resolveConsultIntake({ title: "t", body, defaults: { skill_level: "中級" } });
    expect(resolved.intake.role_title).toBe("プランナー");
    expect(resolved.intake.purpose).toBe("");
    expect(resolved.missing).toEqual([]);
  });

  it("役職語が読めない返信・ラベル付きの値は受け取らず、 再び聞く", () => {
    for (const reply of ["よく見ろポンコツロボット", "役職: ロボット"]) {
      const body = `x\n${consultIntakeReplyBlock(reply)}`;
      const resolved = resolveConsultIntake({ title: "t", body, defaults: { skill_level: "中級" } });
      expect(resolved.intake.role_title).toBe("");
      expect(resolved.missing).toContain("role_title");
    }
  });

  it("保存済みの自由記述は役職語だけを使い、 読めなければ聞く", () => {
    const read = resolveConsultIntake({ title: "t", body: "x", defaults: { role_title: complaint } });
    expect(read.intake.role_title).toBe("プランナー");
    const unread = resolveConsultIntake({ title: "t", body: "x", defaults: { role_title: "ロボット" } });
    expect(unread.missing).toContain("role_title");
  });

  it("Discord のロールから決まった役職は本文・返信・既定値より優先し、 聞かず確認文にも入れない", () => {
    const body = `役職: エンジニア\n${consultIntakeReplyBlock("役職: デザイナー")}`;
    const resolved = resolveConsultIntake({
      title: "t", body, defaults: { role_title: "マネージャー" }, roleFromDiscord: "サウンド",
    });
    expect(resolved.intake.role_title).toBe("サウンド");
    expect(resolved.missing).not.toContain("role_title");
    expect(resolved.fromDefaults).toEqual([]);
  });

  it("役職を聞いていた返信の級の語を含む部分は技術レベルに使う", () => {
    const body = `x\n${consultIntakeReplyBlock("中級のプランナーです")}`;
    const resolved = resolveConsultIntake({ title: "t", body });
    expect(resolved.intake).toMatchObject({ role_title: "プランナー", skill_level: "中級のプランナーです", purpose: "" });
  });
});

describe("技術レベルと公開ページ (SPEC-CONSULT-SKILL-SOURCE)", () => {
  const role = "役職: エンジニア";

  it("公開ページからの判定は依頼者メモより先で、 本人が書いた値には負ける", () => {
    const defaults = { skill_level: "初級" };
    const judged = resolveConsultIntake({ title: "t", body: role, defaults, assessedLevel: "中級" });
    expect(judged.intake.skill_level).toBe("中級");
    expect(judged.fromDefaults).toContain("skill_level");
    const stated = resolveConsultIntake({ title: "t", body: `${role}\n技術レベル: 上級`, defaults, assessedLevel: "中級" });
    expect(stated.intake.skill_level).toBe("上級");
    const replied = resolveConsultIntake({
      title: "t", body: `${role}\n${consultIntakeReplyBlock("上級です")}`, assessedLevel: "中級",
    });
    expect(replied.intake.skill_level).toBe("上級");
  });

  it("本文の参考リンクは本人の URL にせず、 指定のある行だけ読む", () => {
    expect(consultProfileUrls("この記事 https://example.com/ddd を読みました")).toEqual({});
    expect(consultProfileUrls("ポートフォリオ: https://example.com/me")).toEqual({ portfolio: "https://example.com/me" });
  });

  it("聞き返しへの URL の返信は本人の URL にし、 技術レベルや目的の文にしない", () => {
    const body = `${role}\n${consultIntakeReplyBlock("これです https://github.com/someone")}`;
    expect(consultProfileUrls(body)).toEqual({ github: "https://github.com/someone" });
    const resolved = resolveConsultIntake({ title: "t", body });
    expect(resolved.intake.skill_level).toBe("");
    expect(resolved.missing).toContain("skill_level");
    expect(resolved.intake.purpose).not.toContain("github");
  });

  it("聞き返しは公開 URL を勧め、 判定できなかったときはそう伝える", () => {
    const resolved = resolveConsultIntake({ title: "t", body: role });
    expect(buildConsultIntakeQuestion(resolved)).toContain("GitHub かポートフォリオの公開 URL");
    expect(buildConsultIntakeQuestion(resolved, { profileUnreadable: true })).toContain("判定できませんでした");
  });
});

describe("normalizeConsultIntake", () => {
  it("trims values, drops non-strings and clips long input", () => {
    const intake = normalizeConsultIntake({
      topic: "  集約  ",
      skill_level: 3,
      role_title: "x".repeat(MAX_CONSULT_INTAKE_FIELD_CHARS + 5),
    });
    expect(intake.topic).toBe("集約");
    expect(intake.skill_level).toBe("");
    expect(intake.role_title).toHaveLength(MAX_CONSULT_INTAKE_FIELD_CHARS);
    expect(isConsultIntakeComplete(intake)).toBe(false);
    expect(isConsultIntakeComplete({ topic: "a", skill_level: "b", role_title: "c", purpose: "" })).toBe(true);
  });
});
