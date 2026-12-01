import { Hono } from "hono";
import { describe, expect, it, vi } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import { requesterProfilesRouter } from "./requester-profiles.js";

function makeApp() {
  const repo = new RequesterProfilesRepo(makeTestDb());
  return { repo, app: new Hono().route("/v1/requester-profiles", requesterProfilesRouter({ repo })) };
}

const put = (body: unknown): RequestInit => ({
  method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify(body),
});

describe("requesterProfilesRouter", () => {
  it("upserts notes per company and lists them separately (CC-DLG-INV-01)", async () => {
    const { app } = makeApp();
    const created = await app.request("/v1/requester-profiles", put({
      platform: "discord", platform_user_id: "111", skill_level: "中級", role_title: "エンジニア", activities: "Unity のゲーム開発",
    }));
    expect(created.status).toBe(200);
    await app.request("/v1/requester-profiles", put({ subsidiary_id: "glab", platform: "discord", platform_user_id: "111", notes: "外部" }));
    await app.request("/v1/requester-profiles", put({ platform: "discord", platform_user_id: "111", notes: "DDD を学習中" }));

    const head = await (await app.request("/v1/requester-profiles")).json() as { profiles: Array<Record<string, string>> };
    expect(head.profiles).toMatchObject([{
      skill_level: "中級", role_title: "エンジニア", activities: "Unity のゲーム開発", notes: "DDD を学習中",
    }]);
    const glab = await (await app.request("/v1/requester-profiles?subsidiary_id=glab")).json() as { profiles: unknown[] };
    expect(glab.profiles).toMatchObject([{ notes: "外部", skill_level: "" }]);
  });

  it("reads a registered public page ahead of the consultation (SPEC-CONSULT-SKILL-SOURCE)", async () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    const assess = vi.fn(async () => null);
    const app = new Hono().route("/v1/requester-profiles", requesterProfilesRouter({ repo, assess }));
    const base = { platform: "discord", platform_user_id: "111" };
    const saved = await app.request("/v1/requester-profiles", put({ ...base, github_url: "https://github.com/someone/repo" }));
    expect(await saved.json()).toMatchObject({ profile: { github_url: "https://github.com/someone" } });
    expect(assess).toHaveBeenCalledWith({ subsidiary_id: null, platform: "discord", platform_user_id: "111" });
    expect((await app.request("/v1/requester-profiles", put({ ...base, github_url: "https://example.com/x" }))).status).toBe(400);
    expect((await app.request("/v1/requester-profiles", put({ ...base, portfolio_url: "file:///etc/passwd" }))).status).toBe(400);
  });

  it("imports a judgement only with its level, basis and source, without re-reading", async () => {
    const repo = new RequesterProfilesRepo(makeTestDb());
    const assess = vi.fn(async () => null);
    const app = new Hono().route("/v1/requester-profiles", requesterProfilesRouter({ repo, assess }));
    const base = { platform: "discord", platform_user_id: "111" };
    expect((await app.request("/v1/requester-profiles", put({ ...base, assessed_level: "中級" }))).status).toBe(400);
    const imported = await app.request("/v1/requester-profiles", put({
      ...base, github_url: "https://github.com/someone", assessed_level: "中級", assessment_basis: "記述を基準に当てた判断",
      assessment_source: "report", assessment_ai_assistance: "形跡あり",
    }));
    expect(await imported.json()).toMatchObject({
      profile: { assessed_level: "中級", assessment_source: "report", assessment_ai_assistance: "形跡あり" },
    });
    expect(assess).not.toHaveBeenCalled();

    const cleared = await app.request("/v1/requester-profiles", put({
      ...base, assessed_level: "", assessment_basis: "", assessment_source: "",
    }));
    expect(await cleared.json()).toMatchObject({
      profile: { assessed_level: "", assessment_ai_assistance: "", assessed_at: null, github_url: "https://github.com/someone" },
    });
  });

  it("rejects malformed identities and deletes rows", async () => {
    const { app, repo } = makeApp();
    expect((await app.request("/v1/requester-profiles", put({ platform: "discord", platform_user_id: "a b" }))).status).toBe(400);
    const profile = repo.upsert({ subsidiary_id: null, platform: "discord", platform_user_id: "111" }, {});
    expect((await app.request(`/v1/requester-profiles/${profile.id}`, { method: "DELETE" })).status).toBe(200);
    expect((await app.request(`/v1/requester-profiles/${profile.id}`, { method: "DELETE" })).status).toBe(404);
  });
});
