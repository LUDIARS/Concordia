import { describe, it, expect, beforeEach } from "vitest";
import { Hono } from "hono";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { SubsidiaryRepo } from "../src/db/subsidiary-repo.js";
import { DelegationRepo } from "../src/db/delegation-repo.js";
import { subsidiaryRouter } from "../src/api/subsidiary.js";
import { TeamsRepo } from "../src/db/teams-repo.js";
import {
  DiscordChannelGuildMismatchError,
  type SubsidiaryDiscordReader,
} from "../src/subsidiary/discord-read.js";

function makeApp(options: {
  discordRead?: SubsidiaryDiscordReader;
  log?: { warn: (message: string) => void };
} = {}) {
  const db = makeTestDb();
  const repo = new SubsidiaryRepo(testDbPort(db));
  const delegationRepo = new DelegationRepo(testDbPort(db));
  const teams = new TeamsRepo(testDbPort(db));
  const manager = { isRunning: () => false, stop: async () => ({ ok: true }) } as never;
  const secretBox = { encrypt: (s: string) => s, decrypt: (s: string) => s } as never;
  const app = new Hono();
  app.route("/v1/subsidiaries", subsidiaryRouter({
    repo,
    delegationRepo,
    manager,
    secretBox,
    teams,
    ...(options.discordRead ? { discordRead: options.discordRead } : {}),
    ...(options.log ? { log: options.log } : {}),
  }));
  return { app, repo, delegationRepo, teams };
}

async function json(app: Hono, method: string, path: string, body?: unknown) {
  const res = await app.request(path, {
    method,
    headers: body !== undefined ? { "content-type": "application/json" } : undefined,
    body: body !== undefined ? JSON.stringify(body) : undefined,
  });
  return { status: res.status, body: (await res.json().catch(() => null)) as any };
}

describe("SubsidiaryRepo owned delegations", () => {
  let repo: SubsidiaryRepo;
  let subId: string;
  beforeEach(async () => {
    const db = makeTestDb();
    repo = new SubsidiaryRepo(testDbPort(db));
    subId = (await repo.create({ name: "co", platform: "discord", enabled: true, guild_id: "g" })).id;
  });

  it("upsert → find → update (cwd/project は所有側で保持)", async () => {
    await repo.upsertDelegation(subId, {
      call_name: "fix", title: "修正", target_provider: "claude",
      prompt_template: "p", default_cwd: "E:/a", project: "Pictor",
    });
    let row = (await repo.findDelegation(subId, "fix"))!;
    expect(row.default_cwd).toBe("E:/a");
    expect(row.project).toBe("Pictor");
    // 部分更新: project だけ変える (他は据え置き)。
    await repo.upsertDelegation(subId, { call_name: "fix", project: "Ergo" });
    row = (await repo.findDelegation(subId, "fix"))!;
    expect(row.project).toBe("Ergo");
    expect(row.default_cwd).toBe("E:/a");
    expect(row.title).toBe("修正");
  });

  it("setDefaultDelegation は 1 件だけ立てる", async () => {
    await repo.upsertDelegation(subId, { call_name: "a", target_provider: "claude" });
    await repo.upsertDelegation(subId, { call_name: "b", target_provider: "claude" });
    await repo.setDefaultDelegation(subId, "a");
    await repo.setDefaultDelegation(subId, "b");
    const rows = await repo.listDelegations(subId);
    expect(rows.filter((r) => r.is_default === 1).map((r) => r.call_name)).toEqual(["b"]);
    expect((await repo.defaultDelegation(subId))?.call_name).toBe("b");
  });

  it("remove で消える", async () => {
    await repo.upsertDelegation(subId, { call_name: "x", target_provider: "claude" });
    expect(await repo.removeDelegation(subId, "x")).toBe(true);
    expect(await repo.findDelegation(subId, "x")).toBeNull();
  });
});

describe("subsidiary owned-delegation API", () => {
  let app: Hono;
  let repo: SubsidiaryRepo;
  let delegationRepo: DelegationRepo;
  let subId: string;
  beforeEach(async () => {
    const m = makeApp();
    app = m.app; repo = m.repo; delegationRepo = m.delegationRepo;
    subId = (await repo.create({ name: "co", platform: "discord", enabled: true, guild_id: "g" })).id;
  });

  it("clone: グローバルテンプレを所有 delegation に複製する", async () => {
    await delegationRepo.createTemplate({
      call_name: "fix-content", title: "誤字修正", target_provider: "claude",
      prompt_template: "fix ${f}", default_cwd: "E:/p", project: "Pictor",
      input_schema: [{ name: "f", type: "string", required: true }],
    });
    const r = await json(app, "POST", `/v1/subsidiaries/${subId}/delegations/clone`, { call_name: "fix-content", is_default: true });
    expect(r.status).toBe(201);
    expect(r.body.delegation).toMatchObject({ call_name: "fix-content", project: "Pictor", default_cwd: "E:/p", is_default: true });
    // 一覧 (GET /:id) に所有 delegation が input_schema 配列付きで載る。
    const g = await json(app, "GET", `/v1/subsidiaries/${subId}`);
    expect(g.body.delegations[0].call_name).toBe("fix-content");
    expect(Array.isArray(g.body.delegations[0].input_schema)).toBe(true);
  });

  it("PUT (JSON 貼付) で upsert → GET export で可搬 JSON を取り出す", async () => {
    const put = await json(app, "PUT", `/v1/subsidiaries/${subId}/delegations/my-task`, {
      target_provider: "codex", title: "T", prompt_template: "do", default_cwd: "E:/q", project: "Ergo",
    });
    expect(put.status).toBe(200);
    expect(put.body.delegation).toMatchObject({
      call_name: "my-task",
      project: "Ergo",
      target_provider: "codex",
    });
    const ex = await json(app, "GET", `/v1/subsidiaries/${subId}/delegations/my-task/export`);
    expect(ex.status).toBe(200);
    expect(ex.body.delegation).toMatchObject({
      kind: "concordia.delegation",
      call_name: "my-task",
      project: "Ergo",
      default_cwd: "E:/q",
      target_provider: "codex",
    });
  });

  it("default エンドポイントで既定を切り替え、 delete で消す", async () => {
    await json(app, "PUT", `/v1/subsidiaries/${subId}/delegations/a`, { target_provider: "claude" });
    await json(app, "PUT", `/v1/subsidiaries/${subId}/delegations/b`, { target_provider: "claude" });
    const d = await json(app, "POST", `/v1/subsidiaries/${subId}/delegations/b/default`);
    expect(d.status).toBe(200);
    expect(d.body.delegations.find((x: any) => x.call_name === "b").is_default).toBe(true);
    const del = await json(app, "DELETE", `/v1/subsidiaries/${subId}/delegations/a`);
    expect(del.body.ok).toBe(true);
  });

  it("clone は不明テンプレで 404", async () => {
    const r = await json(app, "POST", `/v1/subsidiaries/${subId}/delegations/clone`, { call_name: "missing" });
    expect(r.status).toBe(404);
  });
});

describe("subsidiary team ownership API", () => {
  it("accepts only an owned team as default and blocks deletion while teams remain", async () => {
    const { app, repo, teams } = makeApp();
    const child = await repo.create({ name: "child", platform: "discord" });
    const other = await repo.create({ name: "other", platform: "discord" });
    const ownedTeam = await teams.create({ name: "Owned", slug: "owned", subsidiary_id: child.id });
    const otherTeam = await teams.create({ name: "Other", slug: "other", subsidiary_id: other.id });

    const rejected = await json(app, "PATCH", `/v1/subsidiaries/${child.id}`, {
      default_team_id: otherTeam.id,
    });
    expect(rejected.status).toBe(400);

    const accepted = await json(app, "PATCH", `/v1/subsidiaries/${child.id}`, {
      default_team_id: ownedTeam.id,
    });
    expect(accepted.status).toBe(200);
    expect(accepted.body.subsidiary.default_team_id).toBe(ownedTeam.id);

    const detail = await json(app, "GET", `/v1/subsidiaries/${child.id}`);
    expect(detail.body.teams.map((team: { id: string }) => team.id)).toEqual([ownedTeam.id]);

    const deletion = await json(app, "DELETE", `/v1/subsidiaries/${child.id}`);
    expect(deletion.status).toBe(409);
  });
});

describe("subsidiary Discord read API", () => {
  const guildId = "123456789012345678";
  const channelId = "223456789012345678";

  it("validates Discord IDs before calling the reader", async () => {
    let calls = 0;
    const discordRead: SubsidiaryDiscordReader = {
      listChannels: async () => [],
      readMessages: async () => { calls += 1; return []; },
    };
    const { app, repo } = makeApp({ discordRead });
    const sub = await repo.create({ name: "co", platform: "discord", guild_id: guildId });
    const result = await json(app, "GET", `/v1/subsidiaries/${sub.id}/discord/channels/not-a-snowflake/messages`);
    expect(result).toMatchObject({ status: 400, body: { error: "invalid_discord_id" } });
    expect(calls).toBe(0);
  });

  it("does not expose upstream Discord error details", async () => {
    const discordRead: SubsidiaryDiscordReader = {
      listChannels: async () => { throw new Error("upstream diagnostic details"); },
      readMessages: async () => [],
    };
    const { app, repo } = makeApp({ discordRead });
    const sub = await repo.create({ name: "co", platform: "discord", guild_id: guildId });
    const result = await json(app, "GET", `/v1/subsidiaries/${sub.id}/discord/channels`);
    expect(result).toEqual({ status: 502, body: { error: "discord_api_error" } });
  });

  it("returns 403 for a channel outside the subsidiary guild", async () => {
    const discordRead: SubsidiaryDiscordReader = {
      listChannels: async () => [],
      readMessages: async () => { throw new DiscordChannelGuildMismatchError(); },
    };
    const { app, repo } = makeApp({ discordRead });
    const sub = await repo.create({ name: "co", platform: "discord", guild_id: guildId });
    const result = await json(app, "GET", `/v1/subsidiaries/${sub.id}/discord/channels/${channelId}/messages`);
    expect(result).toMatchObject({ status: 403, body: { error: "channel_not_in_subsidiary_guild" } });
  });
});
