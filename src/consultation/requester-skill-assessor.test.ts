/**
 * 公開ページを読んで依頼者メモへ級を保存する流れ (spec/feature/tech-consultation.md §3.2)。
 */
import { describe, expect, it, vi } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import { createRequesterSkillAssessor, type RequesterSkillAssessorPorts } from "./requester-skill-assessor.js";

const identity = { subsidiary_id: null, platform: "discord" as const, platform_user_id: "111" };
const urls = { github: "https://github.com/someone" };
const verdict = (level: string) => JSON.stringify({ level, strengths: "s", concerns: "c", ai_assistance: "a", basis: "b" });

function setup(patch: Partial<RequesterSkillAssessorPorts> = {}) {
  const profiles = new RequesterProfilesRepo(makeTestDb());
  const mocks = {
    readGitHub: vi.fn(async (_user: string): Promise<string | null> => "公開コード"),
    runModel: vi.fn(async (_prompt: string): Promise<string | null> => verdict("中級")),
    warn: vi.fn((_message: string) => undefined),
  };
  const assessor = createRequesterSkillAssessor({ profiles, readPage: async () => null, ...mocks, ...patch });
  return { profiles, ...mocks, assessor };
}

describe("createRequesterSkillAssessor", () => {
  it("読んで判定し、 級と所見と由来を依頼者メモへ保存する。 次は読み直さない", async () => {
    const ctx = setup();
    const onReading = vi.fn();
    expect(await ctx.assessor.assess(identity, urls, onReading)).toBe("中級");
    expect(ctx.readGitHub).toHaveBeenCalledWith("someone");
    expect(ctx.profiles.find(identity)).toMatchObject({
      github_url: urls.github, assessed_level: "中級", assessment_ai_assistance: "a", assessment_basis: "b",
      assessment_source: "public_code", skill_level: "",
    });
    expect(await ctx.assessor.assess(identity, {}, onReading)).toBe("中級");
    expect(ctx.runModel).toHaveBeenCalledTimes(1);
    expect(onReading).toHaveBeenCalledTimes(1);
  });

  it("同じ人を同時に読まない", async () => {
    const ctx = setup();
    await Promise.all([ctx.assessor.assess(identity, urls), ctx.assessor.assess(identity, urls)]);
    expect(ctx.runModel).toHaveBeenCalledTimes(1);
  });

  it("URL が無ければ読まずに null を返す", async () => {
    const ctx = setup();
    expect(await ctx.assessor.assess(identity)).toBeNull();
    expect(ctx.runModel).not.toHaveBeenCalled();
    expect(ctx.profiles.find(identity)).toBeNull();
  });

  it("判定しないは記録して級を返さない", async () => {
    const ctx = setup({ runModel: vi.fn(async () => verdict("判定しない")) });
    expect(await ctx.assessor.assess(identity, urls)).toBeNull();
    expect(ctx.profiles.find(identity)?.assessed_at).not.toBeNull();
  });

  it("読めないときは保存せず例外にせず、 URL や本文をログへ出さない", async () => {
    const ctx = setup({ readGitHub: vi.fn(async () => { throw new Error("https://github.com/someone 403"); }) });
    expect(await ctx.assessor.assess(identity, urls)).toBeNull();
    expect(ctx.profiles.find(identity)).toMatchObject({ github_url: urls.github, assessed_at: null });
    expect(ctx.runModel).not.toHaveBeenCalled();
    expect(JSON.stringify(ctx.warn.mock.calls)).not.toContain("someone");
  });

  it("読んでいる間に URL が替わったら古い読みで上書きしない", async () => {
    const ctx = setup();
    ctx.runModel.mockImplementationOnce(async () => {
      ctx.profiles.upsert(identity, { github_url: "https://github.com/other" });
      return verdict("上級");
    });
    expect(await ctx.assessor.assess(identity, urls)).toBeNull();
    expect(ctx.profiles.find(identity)).toMatchObject({ assessed_level: "", assessed_at: null });
  });
});
