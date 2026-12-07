import { describe, expect, it, vi } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { UsageBudgetsRepo } from "../db/usage-budgets-repo.js";
import { UsageBudgetMultipliersRepo } from "../db/usage-budget-multipliers-repo.js";
import { UsageBudgetTracker } from "../cost/usage-budget-tracker.js";
import type { SessionRow } from "../shared/types.js";
import { usageBudgetsRouter } from "./usage-budgets.js";

function setup() {
  const budgets = new UsageBudgetsRepo(makeTestDb());
  const now = Date.now();
  const sessions = [{ id: "s1", team_id: null, started_at: Math.floor(now / 1000), metadata: JSON.stringify({ discord_requester_user_id: "123456789" }) }] as unknown as SessionRow[];
  const tracker = new UsageBudgetTracker({
    budgets,
    sessionsInRange: () => sessions,
    readUsage: async () => ({ total: 1_000 }),
    now: () => now,
  });
  return { app: usageBudgetsRouter({ budgets, tracker }), budgets };
}

describe("usage budgets API", () => {
  it("lists no budgets without counting this month's sessions when none is set", async () => {
    // 予算が 0 件なら一覧は空 (集計しても結果は同じ) なので、 全セッションの集計を走らせない。
    const budgets = new UsageBudgetsRepo(makeTestDb());
    const sessionsInRange = vi.fn((): SessionRow[] => []);
    const readUsage = vi.fn(async () => ({ total: 1_000 }));
    const tracker = new UsageBudgetTracker({ budgets, sessionsInRange, readUsage, now: () => Date.now() });
    const app = usageBudgetsRouter({ budgets, tracker });
    expect(await (await app.request("/")).json()).toEqual({ budgets: [] });
    expect(sessionsInRange).not.toHaveBeenCalled();
    expect(readUsage).not.toHaveBeenCalled();
  });

  it("sets a budget, lists it with this month's consumption and removes it", async () => {
    const { app } = setup();
    const put = await app.request("/user/123456789", {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ limit_tokens: 4_000, updated_by: "900" }),
    });
    expect(put.status).toBe(200);
    const listed = await (await app.request("/")).json() as { budgets: Array<Record<string, unknown>> };
    expect(listed.budgets).toEqual([expect.objectContaining({ scope: "user", target_id: "123456789", consumed_tokens: 1_000, ratio: 0.25 })]);
    expect(await (await app.request("/user/123456789", { method: "DELETE" })).json()).toEqual({ removed: true });
  });

  it("lists this month's consumption per user, with or without a budget", async () => {
    const { app } = setup();
    const before = await (await app.request("/users")).json() as { month: string; users: unknown[] };
    expect(before.month).toMatch(/^\d{4}-\d{2}$/);
    expect(before.users).toEqual([{ user_id: "123456789", consumed_tokens: 1_000, team_tokens: 0, budget: null }]);
    await app.request("/user/123456789", {
      method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ limit_tokens: 2_000 }),
    });
    const after = await (await app.request("/users")).json() as { users: unknown[] };
    expect(after.users).toEqual([{
      user_id: "123456789", consumed_tokens: 1_000, team_tokens: 0,
      budget: { limit_tokens: 2_000, consumed_tokens: 1_000, ratio: 0.5, exhausted: false },
    }]);
  });

  it("rejects an invalid scope or limit", async () => {
    const { app } = setup();
    expect((await app.request("/org/1", { method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ limit_tokens: 1 }) })).status).toBe(400);
    expect((await app.request("/user/1", { method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify({ limit_tokens: -1 }) })).status).toBe(400);
  });

  it("answers whether a launch may start and explains a used-up budget", async () => {
    const { app, budgets } = setup();
    expect(await (await app.request("/check?user=123456789")).json()).toMatchObject({ allowed: true });
    budgets.upsert({ scope: "user", target_id: "123456789", limit_tokens: 1_000, updated_by: null });
    const refused = (await (await app.request("/check?user=123456789")).json()) as { notice: string };
    expect(refused).toMatchObject({ allowed: false, exhausted: true, notice: expect.stringContaining("使い切ったため") });
    // Bot がチャットへ返す文面なので、 使用量・上限の数値は含めない (neco 決定 2026-12-06)。
    expect(refused.notice).not.toMatch(/[0-9]/);
  });
});

describe("usage budgets API — role multipliers and suspensions", () => {
  function setupWith(overrides: Partial<Parameters<typeof usageBudgetsRouter>[0]> = {}) {
    const db = makeTestDb();
    const budgets = new UsageBudgetsRepo(db);
    const multipliers = new UsageBudgetMultipliersRepo(db);
    const now = Date.now();
    const sessions = [{ id: "s1", team_id: null, started_at: Math.floor(now / 1000), metadata: JSON.stringify({ discord_requester_user_id: "123456789" }) }] as unknown as SessionRow[];
    const tracker = new UsageBudgetTracker({
      budgets,
      sessionsInRange: () => sessions,
      readUsage: async () => ({ total: 1_000 }),
      roleMultiplier: () => multipliers.find("10001")?.multiplier ?? 1,
      now: () => now,
    });
    return { app: usageBudgetsRouter({ budgets, tracker, multipliers, ...overrides }), multipliers };
  }
  const json = (body: unknown) => ({ headers: { "content-type": "application/json" }, body: JSON.stringify(body) });

  it("edits a Discord role multiplier, counts consumption with it and drops the role cache", async () => {
    const invalidateRoleCache = vi.fn();
    const { app } = setupWith({ invalidateRoleCache });
    await app.request("/user/123456789", { method: "PUT", ...json({ limit_tokens: 4_000 }) });
    const put = await app.request("/role-multipliers/10001", { method: "PUT", ...json({ guild_id: "900001", multiplier: 2 }) });
    expect(put.status).toBe(200);
    expect(invalidateRoleCache).toHaveBeenCalledTimes(1);
    expect(await (await app.request("/role-multipliers")).json())
      .toMatchObject({ multipliers: [{ role_id: "10001", guild_id: "900001", multiplier: 2 }] });
    const listed = await (await app.request("/")).json() as { budgets: Array<Record<string, unknown>> };
    expect(listed.budgets[0]).toMatchObject({ consumed_tokens: 2_000 });
    expect((await app.request("/role-multipliers/10001", { method: "PUT", ...json({ guild_id: "900001", multiplier: 0 }) })).status).toBe(400);
    expect((await app.request("/role-multipliers/staff", { method: "PUT", ...json({ guild_id: "900001", multiplier: 1 }) })).status).toBe(400);
    expect((await app.request("/role-multipliers/10001", { method: "PUT", ...json({ multiplier: 1 }) })).status).toBe(400);
    expect(await (await app.request("/role-multipliers/10001", { method: "DELETE" })).json()).toEqual({ removed: true });
    expect(invalidateRoleCache).toHaveBeenCalledTimes(2);
  });

  it("lists the Discord roles of each guild, or none while the bot is down", async () => {
    const guilds = [{ guild_id: "900001", guild_name: "本社", roles: [{ id: "10001", name: "新入部員" }] }];
    expect(await (await setupWith({ discordRoles: () => guilds }).app.request("/discord-roles")).json()).toEqual({ guilds });
    expect(await (await setupWith().app.request("/discord-roles")).json()).toEqual({ guilds: [] });
  });

  it("lists suspended sessions and passes a resume with the pressing user", async () => {
    const suspended = {
      id: "s9",
      metadata: JSON.stringify({ budget_suspension: { suspended_at: 1, scope: "user", target_id: "123456789", conversation_id: null, cwd: null, participants: [] } }),
    } as unknown as SessionRow;
    const resume = vi.fn(async () => ({ ok: false as const, status: 403 as const, error: "resume_not_allowed" }));
    const { app } = setupWith({ listSuspended: () => [suspended], resume, internalActorToken: "internal" });
    expect(await (await app.request("/suspensions")).json()).toMatchObject({ suspensions: [{ session_id: "s9", target_id: "123456789" }] });
    // 押した人の ID は、内部トークンを付けた Bot の要求からだけ受ける (spec/feature/personal-contract-auto-stop.md)。
    const unsigned = await app.request("/suspensions/s9/resume", { method: "POST", ...json({ actor_user_id: "987654321" }) });
    expect(unsigned.status).toBe(403);
    expect(((await unsigned.json()) as { error: string }).error).toBe("internal_actor_token_required");
    expect(resume).not.toHaveBeenCalled();
    const res = await app.request("/suspensions/s9/resume", {
      method: "POST",
      headers: { "content-type": "application/json", "x-concordia-internal-token": "internal" },
      body: JSON.stringify({ actor_user_id: "987654321" }),
    });
    expect(res.status).toBe(403);
    expect(resume).toHaveBeenCalledWith("s9", "987654321");
    expect((await app.request("/suspensions/s9/resume", { method: "POST", ...json({}) })).status).toBe(400);
  });
});
