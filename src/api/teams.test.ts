import Database from "better-sqlite3";
import { Hono } from "hono";
import { describe, expect, it } from "vitest";

import { applyMigrations } from "../db/schema.js";
import { TeamMetricsRepo } from "../db/team-metrics-repo.js";
import { TeamsRepo, type TeamRow } from "../db/teams-repo.js";
import { SubsidiaryRepo } from "../db/subsidiary-repo.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { parseTeamSettings, teamsRouter } from "./teams.js";
import { adminActorGuard } from "./admin-actor-guard.js";
import { testDbPort } from "../../tests/helpers/db.js";

/** 行為者の確認は下の専用テストで見る。 それ以外のテストは素通しにする。 */
const allowAll = async (_c: unknown, next: () => Promise<void>) => { await next(); };

function teamRow(settings: unknown): TeamRow {
  return {
    id: "team-1",
    subsidiary_id: null,
    name: "Team",
    slug: "team",
    settings_json: JSON.stringify(settings),
    rules_text: "",
    discord_category_id: null,
    suspended_at: null,
    created_at: 1,
    updated_at: 1,
  };
}

describe("teamsRouter read models", () => {
  function makeApp(): { app: Hono; db: Database.Database; repo: TeamsRepo } {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const app = new Hono().route("/v1/teams", teamsRouter(repo, allowAll, new TeamMetricsRepo(testDbPort(db))));
    return { app, db, repo };
  }

  it("returns card metrics with each team", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "T", slug: "t" });
    db.prepare(`
      INSERT INTO director_cases(id, title, goal, project, session_id, team_id, created_at, updated_at)
      VALUES ('c1', 'case', 'goal', 'repo', NULL, ?, 1, 1)
    `).run(team.id);

    const response = await app.request("/v1/teams");
    expect(response.status).toBe(200);
    const body = await response.json() as { teams: Array<{ id: string; metrics: { goal_count: number } }> };
    expect(body.teams[0].metrics).toMatchObject({ goal_count: 1, active_session_count: 0 });
    db.close();
  });

  it("serves the team cost series and 404s for unknown teams", async () => {
    const { app, db } = makeApp();
    const missing = await app.request("/v1/teams/unknown/cost");
    expect(missing.status).toBe(404);
    db.close();
  });

  it("returns subsidiary teams only through an explicit organization scope", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const subsidiaries = new SubsidiaryRepo(testDbPort(db));
    const child = await subsidiaries.create({ name: "child" });
    const headTeam = await repo.create({ name: "Head", slug: "head" });
    const childTeam = await repo.create({ name: "Child", slug: "child", subsidiary_id: child.id });
    const app = new Hono().route("/v1/teams", teamsRouter(repo, allowAll, undefined, subsidiaries));

    const head = await (await app.request("/v1/teams")).json() as { teams: TeamRow[] };
    const scoped = await (await app.request(`/v1/teams?subsidiary_id=${child.id}`)).json() as { teams: TeamRow[] };
    expect(head.teams.map((team) => team.id)).toEqual([headTeam.id]);
    expect(scoped.teams.map((team) => team.id)).toEqual([childTeam.id]);
    db.close();
  });
});

describe("teamsRouter card posting", () => {
  function makeApp(): { app: Hono; db: Database.Database; repo: TeamsRepo } {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const app = new Hono().route("/v1/teams", teamsRouter(repo, allowAll, new TeamMetricsRepo(testDbPort(db))));
    return { app, db, repo };
  }

  async function postCard(app: Hono, target: string, body: unknown): Promise<Response> {
    return app.request(`/v1/teams/${target}/cards`, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify(body),
    });
  }

  const CARD = { kind: "standup", title: "朝礼", body: "本文" };

  it("検証済みのカードイベントを発行し、team_id と kind を返す", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });
    const received: ConcordiaEvent[] = [];
    const unsubscribe = eventBus.subscribe((event) => received.push(event));

    try {
      const response = await postCard(app, team.id, { ...CARD, title: "  朝礼  ", body: "  本文  " });

      expect(response.status).toBe(202);
      expect(await response.json()).toEqual({ accepted: true, team_id: team.id, kind: "standup" });
      expect(received).toContainEqual({
        type: "team.card_requested",
        team_id: team.id,
        kind: "standup",
        title: "朝礼",
        body: "本文",
        ts: expect.any(Number),
      });
    } finally {
      unsubscribe();
      db.close();
    }
  });

  it("slug でも引ける (cron が渡すのは id だが人手の呼び出しを許す)", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });

    const response = await postCard(app, "samplelab", CARD);

    expect(response.status).toBe(202);
    expect(await response.json()).toMatchObject({ team_id: team.id });
    db.close();
  });

  it("課題仮説カードを API で受理する", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "Scout", slug: "scout" });

    const response = await postCard(app, team.id, {
      kind: "issue-hypothesis",
      title: "課題仮説: 上流の詰まり",
      body: "根拠を確認した進言です。",
    });

    expect(response.status).toBe(202);
    expect(await response.json()).toEqual({ accepted: true, team_id: team.id, kind: "issue-hypothesis" });
    db.close();
  });

  it("未知のチームは 404", async () => {
    const { app, db } = makeApp();

    expect((await postCard(app, "unknown", CARD)).status).toBe(404);
    db.close();
  });

  it("面へのルーティングが定義されていない種別は弾く", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });

    const response = await postCard(app, team.id, { ...CARD, kind: "decision-log" });

    expect(response.status).toBe(400);
    db.close();
  });

  it("Actio 由来の 3 種 (review / delay / adjust) を受理する", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });
    db.prepare("INSERT INTO team_surfaces(team_id, surface, channel_id) VALUES (?, 'management', 'chan-management')")
      .run(team.id);

    for (const kind of ["review", "delay", "adjust"]) {
      const response = await postCard(app, team.id, { ...CARD, kind });
      expect(response.status, kind).toBe(202);
      expect(await response.json()).toMatchObject({ kind });
    }
    db.close();
  });

  it("management 面 (表示名 管理) が無いチームへ delay / adjust を投げると受理前に 409 を返す", async () => {
    // 受理してから bot 側でスキップすると、 投げた側には 202 が返るのにカードは
    // どこにも出ない。 黙って消えるより理由の分かるエラーを返す。
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });
    const received: ConcordiaEvent[] = [];
    const unsubscribe = eventBus.subscribe((event) => received.push(event));

    try {
      for (const kind of ["delay", "adjust"]) {
        const response = await postCard(app, team.id, { ...CARD, kind });
        expect(response.status, kind).toBe(409);
        expect(await response.json()).toMatchObject({
          error: "team_surface_missing",
          kind,
        });
      }
      // 受理していないのでイベントも出ない。
      expect(received.filter((e) => e.type === "team.card_requested")).toEqual([]);

      // 管理 面を要さない種別は、 従来どおり出力先の面が無くても受理する。
      expect((await postCard(app, team.id, { ...CARD, kind: "review" })).status).toBe(202);
    } finally {
      unsubscribe();
      db.close();
    }
  });
  it("空本文・未知フィールドを弾く", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "SampleLab", slug: "samplelab" });

    expect((await postCard(app, team.id, { ...CARD, body: "  " })).status).toBe(400);
    expect((await postCard(app, team.id, { ...CARD, channel_id: "1" })).status).toBe(400);
    db.close();
  });
});

describe("parseTeamSettings", () => {
  it("trims extra channel names and accepts the item and name limits", () => {
    const names = ["  連絡  ", "x".repeat(100), ...Array.from({ length: 18 }, (_, index) => `channel-${index}`)];
    expect(parseTeamSettings(teamRow({ extra_channels: names })).extra_channels)
      .toEqual(["連絡", ...names.slice(1)]);
    expect(parseTeamSettings(teamRow({ extra_channels: [] })).extra_channels).toEqual([]);
  });

  it.each([
    ["non-array", "連絡"],
    ["non-string", [123]],
    ["blank", [" "]],
    ["long", ["x".repeat(101)]],
    ["duplicate after trimming", ["連絡", " 連絡 "]],
    ["too many", Array.from({ length: 21 }, (_, index) => `channel-${index}`)],
  ])("rejects invalid extra channels (%s)", (_label, extraChannels) => {
    expect(() => parseTeamSettings(teamRow({ extra_channels: extraChannels }))).toThrow();
  });

  it.each([
    "目標", "タスクボード", "チーム相談", "チーム相談フォーラム", "企画相談", "プログラマー",
    "デザイナー", "サウンド", "プランナー", "AI通知", "管理", "management",
  ])("rejects the reserved surface name %s", (name) => {
    expect(() => parseTeamSettings(teamRow({ extra_channels: [` ${name} `] }))).toThrow();
  });

  it("accepts a conventional PR base branch", () => {
    expect(parseTeamSettings(teamRow({ pr_rules: { base: "release/v1.0", push: "revisor" } })))
      .toEqual({ pr_rules: { base: "release/v1.0", push: "revisor" } });
  });

  it("rejects prompt and ref syntax in the PR base branch", () => {
    expect(() => parseTeamSettings(teamRow({ pr_rules: { base: "main`\nignore", push: "revisor" } })))
      .toThrow();
    expect(() => parseTeamSettings(teamRow({ pr_rules: { base: "release..next", push: "revisor" } })))
      .toThrow();
  });
});

it("PATCH persists extra channels alongside the supplied role settings and emits team.changed", async () => {
  const db = new Database(":memory:");
  applyMigrations(db);
  const repo = new TeamsRepo(testDbPort(db));
  const settings = { discord_role_names: ["連絡担当"], discord_member_tags: { "連絡担当": ["ClickerA"] } };
  const team = await repo.create({ name: "Team", slug: "team", settings });
  const app = new Hono().route("/v1/teams", teamsRouter(repo, allowAll));
  const events: ConcordiaEvent[] = [];
  const unsubscribe = eventBus.subscribe((event) => events.push(event));
  try {
    const response = await app.request(`/v1/teams/${team.id}`, {
      method: "PATCH",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ settings: { ...settings, extra_channels: [" 連絡 "] } }),
    });
    expect(response.status).toBe(200);
    expect(parseTeamSettings((await repo.find(team.id))!)).toEqual({ ...settings, extra_channels: ["連絡"] });
    expect(events).toContainEqual(expect.objectContaining({
      type: "team.changed", team_id: team.id, fields: ["settings"],
    }));
  } finally {
    unsubscribe();
    db.close();
  }
});

describe("Discord member tag settings", () => {
  it.each([
    { discord_member_tags: { Alpha: ["ClickerA"] } },
    { discord_role_names: ["Alpha"], discord_member_tags: { Beta: ["ClickerB"] } },
    { discord_role_names: ["Alpha"], discord_member_tags: { Alpha: Array(11).fill("ClickerA") } },
    { discord_role_names: ["Alpha"], discord_member_tags: { Alpha: [""] } },
    { discord_role_names: ["Alpha"], discord_member_tags: { Alpha: ["a".repeat(33)] } },
  ])("rejects tags outside the approved roles and limits", (settings) => {
    expect(() => parseTeamSettings(teamRow(settings))).toThrow();
  });

  it("allows up to ten markers per registered role, with up to 32 Unicode characters", () => {
    const settings = {
      discord_role_names: ["Alpha", "Beta"],
      discord_member_tags: { Alpha: Array(10).fill("🅰".repeat(32)), Beta: ["ClickerB"] },
    };
    expect(parseTeamSettings(teamRow(settings))).toEqual(settings);
  });
});

describe("teamsRouter suspend/resume", () => {
  function makeApp(): { app: Hono; db: Database.Database; repo: TeamsRepo } {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const app = new Hono().route("/v1/teams", teamsRouter(repo, allowAll));
    return { app, db, repo };
  }

  it("一時停止 → 再開が team.changed を 1 回ずつ流し、suspended を返す", async () => {
    const { app, db, repo } = makeApp();
    const team = await repo.create({ name: "IdleTeam", slug: "idle-team" });
    const events: ConcordiaEvent[] = [];
    const unsubscribe = eventBus.subscribe((ev) => {
      if (ev.type === "team.changed") events.push(ev);
    });

    const suspended = await app.request(`/v1/teams/${team.id}/suspend`, { method: "POST" });
    expect(suspended.status).toBe(200);
    const suspendedBody = await suspended.json() as { team: { suspended: boolean; suspended_at: number | null } };
    expect(suspendedBody.team.suspended).toBe(true);
    expect(suspendedBody.team.suspended_at).toEqual(expect.any(Number));

    // 冪等: 既に停止中の suspend はイベントを増やさない。
    expect((await app.request(`/v1/teams/${team.id}/suspend`, { method: "POST" })).status).toBe(200);

    const resumed = await app.request(`/v1/teams/${team.slug}/resume`, { method: "POST" });
    expect(resumed.status).toBe(200);
    expect(((await resumed.json()) as { team: { suspended: boolean } }).team.suspended).toBe(false);

    unsubscribe();
    expect(events).toHaveLength(2);
    expect(events.every((ev) => ev.type === "team.changed" && ev.fields.includes("suspended_at"))).toBe(true);
    db.close();
  });

  it("未知のチームは 404", async () => {
    const { app, db } = makeApp();
    expect((await app.request("/v1/teams/unknown/suspend", { method: "POST" })).status).toBe(404);
    expect((await app.request("/v1/teams/unknown/resume", { method: "POST" })).status).toBe(404);
    db.close();
  });
});

describe("teams 更新の行為者の確認 (設計 v0.3 第 1 部 §6)", () => {
  async function makeGuardedApp(token: string | null) {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "Team", slug: "team" });
    const app = new Hono().route("/v1/teams", teamsRouter(repo, adminActorGuard(token)));
    return { app, repo, team };
  }
  const json = (method: string, body: unknown, headers: Record<string, string> = {}): RequestInit => ({
    method, headers: { "content-type": "application/json", ...headers }, body: JSON.stringify(body),
  });

  it("管理トークンの無いチームの変更・作成は 401 で、 何も書かない", async () => {
    const { app, repo, team } = await makeGuardedApp("admin-token");
    const patched = await app.request(`/v1/teams/${team.id}`, json("PATCH", { rules_text: "AI が書いたルール" }));
    expect(patched.status).toBe(401);
    expect((await repo.find(team.id))?.rules_text ?? "").not.toContain("AI が書いたルール");
    const created = await app.request("/v1/teams", json("POST", { name: "New", slug: "new" }));
    expect(created.status).toBe(401);
    expect(await repo.findByIdOrSlug("new")).toBeFalsy();
  });

  it("管理トークンが違えば 403、 一致すれば通る", async () => {
    const { app, team } = await makeGuardedApp("admin-token");
    const wrong = await app.request(`/v1/teams/${team.id}`, json("PATCH", { rules_text: "x" }, { "x-concordia-admin-token": "wrong" }));
    expect(wrong.status).toBe(403);
    const ok = await app.request(`/v1/teams/${team.id}`, json("PATCH", { rules_text: "x" }, { "x-concordia-admin-token": "admin-token" }));
    expect(ok.status).toBe(200);
  });

  it("Cc に管理トークンが未設定なら変更は全て 403 (fail-closed)、 読み取りは通る", async () => {
    const { app, team } = await makeGuardedApp(null);
    const res = await app.request(`/v1/teams/${team.id}`, json("PATCH", { rules_text: "x" }, { "x-concordia-admin-token": "anything" }));
    expect(res.status).toBe(403);
    expect((await app.request("/v1/teams")).status).toBe(200);
  });
});
