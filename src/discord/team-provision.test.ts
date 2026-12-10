import { ChannelType, OverwriteType, PermissionFlagsBits, type Message } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ensureTeamDiscordLayout } from "./team-provision.js";
import { collectTeamMessage, discussionOwner } from "./team-discussion.js";

interface FakeTag { id: string; name: string; moderated: boolean; emoji?: unknown }

interface FakeChannel {
  id: string;
  name: string;
  type: ChannelType;
  parentId: string | null;
  availableTags: FakeTag[];
  setName: (name: string) => Promise<FakeChannel>;
  setAvailableTags: (tags: Array<{ id?: string; name: string; moderated: boolean }>) => Promise<FakeChannel>;
  // 権限者限定の面だけが使う。 type 1 = メンバー宛て、 0 = ロール宛て。
  permissionOverwrites: {
    cache: Map<string, { id: string; type: number; permissions: Record<string, boolean> }>;
    edit: (id: string, perms: Record<string, boolean>) => Promise<void>;
    delete: (id: string) => Promise<void>;
  };
}

function makeGuild() {
  const channels: FakeChannel[] = [];
  let seq = 0;
  let tagSeq = 0;
  const create = vi.fn(async (opts: {
    name: string; type: ChannelType; parent?: string;
    permissionOverwrites?: Array<{ id: string; deny?: bigint[]; allow?: bigint[] }>;
  }) => {
    const overwrites = new Map<string, {
      id: string; type: number; permissions: Record<string, boolean>;
    }>();
    for (const entry of opts.permissionOverwrites ?? []) {
      overwrites.set(entry.id, {
        id: entry.id,
        type: entry.id === "everyone" ? 0 : 1,
        permissions: {},
      });
    }
    const channel: FakeChannel = {
      id: `ch-${++seq}`,
      name: opts.name,
      type: opts.type,
      parentId: opts.parent ?? null,
      // Discord が新規 forum に自動でタグを付けないのと同じく、既定は空。
      availableTags: [],
      permissionOverwrites: {
        cache: overwrites,
        edit: async (id: string, permissions: Record<string, boolean>) => {
          overwrites.set(id, {
            id,
            type: id === "everyone" ? 0 : 1,
            permissions: { ...(overwrites.get(id)?.permissions ?? {}), ...permissions },
          });
        },
        delete: async (id: string) => { overwrites.delete(id); },
      },
      setName: async function (this: FakeChannel, name: string) { this.name = name; return this; },
      setAvailableTags: async function (this: FakeChannel, tags) {
        this.availableTags = tags.map((tag) => ({
          id: tag.id ?? `tag-${++tagSeq}`,
          name: tag.name,
          moderated: tag.moderated,
        }));
        return this;
      },
    };
    channels.push(channel);
    return channel;
  });
  const guild = {
    members: { fetch: vi.fn(async ({ user }: { user: string }) => ({ id: user })) },
    roles: { everyone: { id: "everyone" } },
    client: { user: { id: "bot-1" } },
    channels: {
      cache: { find: (fn: (c: FakeChannel) => boolean) => channels.find(fn) },
      fetch: vi.fn(async (id?: string) => {
        if (id === undefined) return { find: (fn: (c: FakeChannel) => boolean) => channels.find(fn) };
        const found = channels.find((c) => c.id === id);
        if (!found) throw new Error("Unknown Channel");
        return found;
      }),
      create,
    },
  };
  // ensureTeamDiscordLayout が使う channels.fetch / cache.find / create だけを備えた fake。
  return { guild: guild as any, channels, create };
}

function makeTeamDb(teamId = "team-1", name = "チームA") {
  const db = makeTestDb();
  db.prepare(
    "INSERT INTO teams(id, name, slug, created_at, updated_at) VALUES (?, ?, ?, ?, ?)",
  ).run(teamId, name, "team-a", 1, 1);
  return db;
}

function surfaceRows(db: ReturnType<typeof makeTeamDb>, teamId = "team-1") {
  return db.prepare("SELECT surface, channel_id FROM team_surfaces WHERE team_id = ? ORDER BY surface").all(teamId) as
    Array<{ surface: string; channel_id: string }>;
}

describe("ensureTeamDiscordLayout", () => {
  it("provisions category-local extra text once, outside discussion collection, and keeps it after settings removal", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    const configure = (settings: unknown) =>
      db.prepare("UPDATE teams SET settings_json = ? WHERE id = ?").run(JSON.stringify(settings), "team-1");
    const input = { guild, db: testDbPort(db), teamId: "team-1", name: "チームA" };
    try {
      await ensureTeamDiscordLayout(input);
      const before = surfaceRows(db);
      const category = channels.find((channel) => channel.type === ChannelType.GuildCategory)!;
      await guild.channels.create({ name: "連絡", type: ChannelType.GuildText, parent: "another-category" });
      await guild.channels.create({ name: "連絡", type: ChannelType.GuildForum, parent: category.id });
      configure({ extra_channels: ["連絡"] });
      await Promise.all([ensureTeamDiscordLayout(input), ensureTeamDiscordLayout(input)]);
      await ensureTeamDiscordLayout(input);

      const extra = channels.find((channel) => channel.name === "連絡" && channel.parentId === category.id
        && channel.type === ChannelType.GuildText)!;
      const extraCreates = create.mock.calls.filter(([options]) => options.name === "連絡"
        && options.parent === category.id && options.type === ChannelType.GuildText);
      expect(extraCreates).toEqual([[{ name: "連絡", type: ChannelType.GuildText, parent: category.id }]]);
      expect(surfaceRows(db)).toEqual(before);
      expect(await discussionOwner(testDbPort(db), extra.id, category.id)).toBeNull();
      const message = {
        id: "human-post", inGuild: () => true, author: { id: "human", bot: false }, content: "連絡事項",
        channel: { ...extra, isThread: () => false }, createdTimestamp: 1,
      } as unknown as Message;
      expect(await collectTeamMessage(testDbPort(db), () => true, message)).toBe(false);
      expect(db.prepare("SELECT count(*) FROM team_discussion_messages").pluck().get()).toBe(0);

      configure({ extra_channels: [] });
      await ensureTeamDiscordLayout(input);
      expect(channels).toContain(extra);
      expect(surfaceRows(db)).toEqual(before);
    } finally {
      db.close();
    }
  });

  it("初回は本社カテゴリと各面を作成し ID を保存する", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    const category = channels.find((c) => c.type === ChannelType.GuildCategory)!;
    expect(category.name).toBe("チームA");
    const stored = db.prepare("SELECT discord_category_id FROM teams WHERE id = ?").get("team-1") as { discord_category_id: string };
    expect(stored.discord_category_id).toBe(category.id);

    const rows = surfaceRows(db);
    expect(rows).toHaveLength(12);
    expect(rows.some((row) => row.surface === "management")).toBe(true);
    const byName = new Map(channels.filter((c) => c !== category).map((c) => [c.name, c]));
    expect(byName.get("チーム相談フォーラム")?.type).toBe(ChannelType.GuildForum);
    expect(byName.get("AI作業")?.type).toBe(ChannelType.GuildForum);
    for (const removed of ["タスクフォーラム","セッションフォーラム","コスト","direction"]) expect(byName.has(removed)).toBe(false);
    for (const surface of ["目標", "タスクボード", "AI通知", "AI依頼", "管理", "企画相談", "プログラマー", "デザイナー", "サウンド", "プランナー"]) {
      expect(byName.get(surface)?.type).toBe(ChannelType.GuildText);
    }
    for (const channel of channels) {
      if (channel === category) continue;
      expect(channel.parentId).toBe(category.id);
    }
    const managementCreate = create.mock.calls.find(([options]) => options.name === "管理")?.[0];
    expect(managementCreate?.permissionOverwrites).toEqual(expect.arrayContaining([
      expect.objectContaining({ id: "everyone", type: OverwriteType.Role, deny: [PermissionFlagsBits.ViewChannel] }),
      expect.objectContaining({
        id: "bot-1",
        type: OverwriteType.Member,
        allow: expect.arrayContaining([
          PermissionFlagsBits.ViewChannel,
          PermissionFlagsBits.SendMessages,
          PermissionFlagsBits.EmbedLinks,
        ]),
      }),
    ]));
  });

  it("再実行しても保存済み ID を再利用し重複作成しない (冪等)", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    const firstRows = surfaceRows(db);
    const createdOnce = create.mock.calls.length;

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    expect(create.mock.calls.length).toBe(createdOnce);
    expect(channels).toHaveLength(13);
    expect(surfaceRows(db)).toEqual(firstRows);
  });

  it("面が部分的に消えていたら欠落分だけ補完する", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    const before = new Map(surfaceRows(db).map((row) => [row.surface, row.channel_id]));

    // コスト channel を Discord 側から消す (DB には旧 ID が残る)。
    const lost = channels.findIndex((c) => c.name === "サウンド");
    channels.splice(lost, 1);
    const createdBefore = create.mock.calls.length;

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    expect(create.mock.calls.length).toBe(createdBefore + 1);
    const after = new Map(surfaceRows(db).map((row) => [row.surface, row.channel_id]));
    expect(after.get("サウンド")).not.toBe(before.get("サウンド"));
    for (const surface of ["目標", "タスクボード", "企画相談", "チーム相談"]) {
      expect(after.get(surface)).toBe(before.get(surface));
    }
  });

  it("チーム名変更は保存済みカテゴリを rename して引き継ぐ", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    const category = channels.find((c) => c.type === ChannelType.GuildCategory)!;
    const createdBefore = create.mock.calls.length;

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA改" });
    expect(category.name).toBe("チームA改");
    expect(create.mock.calls.length).toBe(createdBefore);
  });

  it("保存 ID が無いとき同名の無関係カテゴリを乗っ取らない", async () => {
    const { guild, channels } = makeGuild();
    const db = makeTeamDb();
    // 無関係の同名カテゴリが既に存在する。
    const unrelated: FakeChannel = await guild.channels.create({ name: "チームA", type: ChannelType.GuildCategory });

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    const stored = db.prepare("SELECT discord_category_id FROM teams WHERE id = ?").get("team-1") as { discord_category_id: string };
    expect(stored.discord_category_id).not.toBe(unrelated.id);
    expect(channels.filter((c) => c.type === ChannelType.GuildCategory)).toHaveLength(2);
  });
});

// 権限者限定の面は「見えてはいけない人に見えない」ことが機能そのもの。
// 面が出来ただけでは足りず、@everyone が閉じ、名簿と overwrite が一致している必要がある。
describe("管理 面の閲覧許可", () => {
  function addStaff(
    db: ReturnType<typeof makeTeamDb>,
    entries: Array<{ id: string; role: string }>,
  ) {
    for (const entry of entries) {
      db.prepare(
        `INSERT INTO staff_members(platform, platform_user_id, display_name, role, first_seen_at, last_seen_at, updated_at)
         VALUES ('discord', ?, ?, ?, 1, 1, 1)
         ON CONFLICT(platform, platform_user_id) DO UPDATE SET role = excluded.role`,
      ).run(entry.id, entry.id, entry.role);
    }
  }

  function managementChannel(channels: Array<{ name: string }>) {
    return channels.find((c) => c.name === "管理") as unknown as {
      permissionOverwrites: {
        cache: Map<string, { id: string; type: number; permissions: Record<string, boolean> }>;
      };
    };
  }

  it("@everyone を閉じ、manager / executive だけに許可する", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    addStaff(db, [
      { id: "u-manager", role: "manager" },
      { id: "u-exec", role: "executive" },
      { id: "u-staff", role: "staff" },
      { id: "bot-1", role: "manager" },
    ]);

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    const overwrites = managementChannel(channels).permissionOverwrites.cache;
    // @everyone は作成時点で deny する (作ってから閉じると隙間ができる)。
    expect(overwrites.has("everyone")).toBe(true);
    expect(overwrites.get("everyone")?.permissions.ViewChannel).toBe(false);
    expect(overwrites.has("u-manager")).toBe(true);
    expect(overwrites.get("u-manager")?.permissions.ViewChannel).toBe(true);
    expect(overwrites.has("u-exec")).toBe(true);
    // staff と未登録は見られない。
    expect(overwrites.has("u-staff")).toBe(false);
    // bot が投稿できないと面が死ぬ。
    expect(overwrites.has("bot-1")).toBe(true);
    const managementCreate = create.mock.calls.find(([options]) => options.name === "管理")?.[0];
    expect(managementCreate?.permissionOverwrites?.filter(({ id }) => id === "bot-1")).toHaveLength(1);
  });

  it("既存の公開チャンネルと不足した bot 権限を再同期で修復する", async () => {
    const { guild, channels } = makeGuild();
    const db = makeTeamDb();
    addStaff(db, [{ id: "u-manager", role: "manager" }]);
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    const overwrites = managementChannel(channels).permissionOverwrites.cache;
    overwrites.delete("everyone");
    overwrites.set("privileged-role", {
      id: "privileged-role",
      type: 0,
      permissions: { ViewChannel: true },
    });
    overwrites.set("bot-1", {
      id: "bot-1",
      type: 1,
      permissions: { ViewChannel: true, SendMessages: false },
    });

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    expect(overwrites.get("everyone")?.permissions.ViewChannel).toBe(false);
    expect(overwrites.get("privileged-role")?.permissions.ViewChannel).toBe(false);
    expect(overwrites.get("bot-1")?.permissions.SendMessages).toBe(true);
    expect(overwrites.get("bot-1")?.permissions.EmbedLinks).toBe(true);
  });

  it("降格・名簿削除された ID の古い許可を外す", async () => {
    const { guild, channels } = makeGuild();
    const db = makeTeamDb();
    addStaff(db, [{ id: "u-manager", role: "manager" }, { id: "u-demoted", role: "manager" }]);
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    expect(managementChannel(channels).permissionOverwrites.cache.has("u-demoted")).toBe(true);

    // 降格と名簿削除。 足すだけの実装だとここで見え続ける。
    addStaff(db, [{ id: "u-demoted", role: "staff" }]);
    db.prepare(`DELETE FROM staff_members WHERE platform_user_id = 'u-manager'`).run();
    addStaff(db, [{ id: "u-new", role: "executive" }]);

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    const overwrites = managementChannel(channels).permissionOverwrites.cache;
    expect(overwrites.has("u-demoted")).toBe(false);
    expect(overwrites.has("u-manager")).toBe(false);
    expect(overwrites.has("u-new")).toBe(true);
    expect(overwrites.has("bot-1")).toBe(true);
  });

  it("既存チームへ後付けしても他の面を書き換えない", async () => {
    const { guild, channels, create } = makeGuild();
    const db = makeTeamDb();
    addStaff(db, [{ id: "u-manager", role: "manager" }]);
    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });
    const before = surfaceRows(db).filter((row) => row.surface !== "management");
    const createdOnce = create.mock.calls.length;

    await ensureTeamDiscordLayout({ guild, db: testDbPort(db), teamId: "team-1", name: "チームA" });

    // 管理 面が既にあるので追加作成は起きない。
    expect(create.mock.calls.length).toBe(createdOnce);
    expect(surfaceRows(db).filter((row) => row.surface !== "management")).toEqual(before);
    expect(surfaceRows(db).some((row) => row.surface === "management")).toBe(true);
  });
});
