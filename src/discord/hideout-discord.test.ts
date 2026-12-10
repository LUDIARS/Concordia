import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { ChannelType, Collection, OverwriteType, PermissionFlagsBits, type Guild } from "discord.js";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { hideoutApproverRole } from "../consultation/hideout/approver-role.js";
import { HideoutService } from "../consultation/hideout/service.js";
import { hideoutMigration } from "../db/hideout-migration.js";
import { HideoutRepo } from "../db/hideout-repo.js";
import { hideoutDiscord } from "./hideout-discord.js";

function fixture(guildId: string, members: readonly string[]) {
  const bot = { id: "bot" };
  const client = { user: bot };
  const channelCache = new Collection<string, unknown>();
  const messageCache = new Collection<string, { id: string; author: typeof bot; content: string }>();
  const overwrites = new Map<string, { id: string; type: OverwriteType }>();
  let failCreateResponse = false;
  let failSendResponse = false;
  let categoryId: string | null = null;
  const guild = {
    id: guildId, client, roles: { everyone: { id: guildId } },
    members: {
      fetch: vi.fn(async (id: string) => {
        if (!members.includes(id)) throw Object.assign(new Error("Unknown Member"), { code: 10007 });
        return { id };
      }),
    },
    channels: {
      cache: channelCache,
      fetch: vi.fn(async (id?: string) => id ? channelCache.get(id) : channelCache),
      create: vi.fn(async (input: {
        name: string; type: ChannelType; parent: string; permissionOverwrites: Array<{ id: string; type: OverwriteType }>;
      }) => {
        if (input.type === ChannelType.GuildCategory) {
          const category = { ...input, id: `${guildId}-category` };
          channelCache.set(category.id, category);
          return category;
        }
        const room = { ...channel, name: input.name, parentId: input.parent };
        channelCache.set(room.id, room);
        for (const overwrite of input.permissionOverwrites) overwrites.set(overwrite.id, overwrite);
        if (failCreateResponse) throw new Error("channel response lost");
        return room;
      }),
    },
  };
  const channel = {
    id: `${guildId}-room`, guild, client, type: ChannelType.GuildText,
    permissionOverwrites: {
      cache: overwrites,
      set: vi.fn(async (entries: Array<{ id: string; type: OverwriteType }>) => {
        overwrites.clear();
        for (const entry of entries) overwrites.set(entry.id, entry);
      }),
      edit: vi.fn(async (id: string) => { overwrites.set(id, { id, type: OverwriteType.Member }); }),
      delete: vi.fn(async (id: string) => { overwrites.delete(id); }),
    },
    messages: { fetch: vi.fn(async () => messageCache) },
    send: vi.fn(async (options: { content: string }) => {
      const message = { id: "guide", author: bot, content: options.content };
      messageCache.set(message.id, message);
      if (failSendResponse) throw new Error("message response lost");
      return message;
    }),
  };
  const port = hideoutDiscord(guild as unknown as Guild, {
    categoryStore: { categoryId: () => categoryId, setCategoryId: async id => { categoryId = id; } },
    rosterIds: () => ["hq-staff", "glab-staff", "bot", "owner", "owner"],
    log: { info: vi.fn(), warn: vi.fn() },
  });
  return { port, guild, channel, failCreate: () => { failCreateResponse = true; }, failSend: () => { failSendResponse = true; } };
}

let db: Database.Database;
let store: HideoutRepo;
const input = { id: "123456789012345678", guildId: "hq", requesterId: "owner" };
const service = () => new HideoutService(new HideoutRepo(testDbPort(db)), vi.fn());

beforeEach(() => {
  db = new Database(":memory:");
  hideoutMigration.up(db);
  store = new HideoutRepo(testDbPort(db));
});
afterEach(() => db.close());

describe("hideout Discord lifecycle", () => {
  it("opens a private guild-scoped room at creation and posts the guide once", async () => {
    const runtime = service();
    const hq = fixture("hq", ["owner", "hq-staff"]);
    const glab = fixture("glab", ["owner", "glab-staff"]);
    await expect(runtime.start(hq.port, input)).resolves.toBe(hq.channel.id);
    await expect(runtime.start(hq.port, input)).resolves.toBe(hq.channel.id);
    await expect(service().start(glab.port, { ...input, id: "223456789012345678", guildId: "glab" })).resolves.toBe(glab.channel.id);
    const creation = hq.guild.channels.create.mock.calls[1][0];
    expect(creation).toMatchObject({
      type: ChannelType.GuildText, parent: "hq-category", name: `hideout-${input.id}`,
      permissionOverwrites: [
        { id: "hq", type: OverwriteType.Role, deny: [PermissionFlagsBits.ViewChannel] },
        ...["owner", "hq-staff", "bot"].map(id => ({ id, type: OverwriteType.Member, allow: expect.arrayContaining([PermissionFlagsBits.ViewChannel]) })),
      ],
    });
    expect(glab.guild.channels.create.mock.calls[1][0].permissionOverwrites.map(entry => entry.id))
      .toEqual(["glab", "owner", "glab-staff", "bot"]);
    expect(hq.channel.send).toHaveBeenCalledTimes(1);
    expect(hq.channel.send).toHaveBeenCalledWith({
      content: expect.stringMatching(/講師とスタッフ[\s\S]+AI は投稿を読まず[\s\S]+invite[\s\S]+remove[\s\S]+close[\s\S]+書き込みはできなく/),
      allowedMentions: { parse: [] }, nonce: input.id, enforceNonce: true,
    });
    expect((await store.find(input.id))?.status).toBe("open");
  });

  it("recovers the existing channel and the existing guide when their responses are lost", async () => {
    const hq = fixture("hq", ["hq-staff", "owner"]);
    hq.failCreate();
    await expect(service().start(hq.port, input)).rejects.toThrow("channel response lost");
    expect((await store.find(input.id))?.channelId).toBeNull();
    hq.failSend();
    await service().recover(hq.port, "hq");
    expect(await store.find(input.id)).toMatchObject({ channelId: hq.channel.id, status: "provisioning" });
    await service().recover(hq.port, "hq");
    expect((await store.find(input.id))?.status).toBe("open");
    expect(hq.guild.channels.create).toHaveBeenCalledTimes(2);
    expect(hq.channel.send).toHaveBeenCalledTimes(1);
  });

  it("enforces management rights after restart and persists viewing access when it closes", async () => {
    const hq = fixture("hq", ["hq-staff", "owner", "guest"]);
    await service().start(hq.port, input);
    const runtime = service();
    const context = { guildId: "hq", channelId: hq.channel.id };
    await expect(runtime.operate(hq.port, { ...context, actorId: "hq-staff", operation: { action: "invite", userId: "guest" } })).resolves.toBeNull();
    await expect(runtime.operate(hq.port, { ...context, actorId: "guest", operation: { action: "close" } })).resolves.toBe("not_allowed");
    await expect(runtime.operate(hq.port, { ...context, actorId: "hq-staff", operation: { action: "remove", userId: "owner" } })).resolves.toBe("cannot_remove_requester");
    await expect(runtime.operate(hq.port, { ...context, actorId: "owner", operation: { action: "remove", userId: "guest" } })).resolves.toBeNull();
    expect(hq.channel.permissionOverwrites.delete).toHaveBeenCalledWith("guest", expect.any(String));
    await expect(runtime.operate(hq.port, { ...context, actorId: "owner", operation: { action: "close" } })).resolves.toBeNull();
    expect(await store.find(input.id)).toMatchObject({
      channelId: hq.channel.id, status: "closed", viewers: [{ id: "owner", reason: "requester" }, { id: "hq-staff", reason: "approver" }],
    });
    expect(hq.channel.permissionOverwrites.edit).toHaveBeenCalledWith("owner", expect.objectContaining({
      SendMessages: false, SendMessagesInThreads: false,
    }), expect.any(Object));
    await expect(service().operate(hq.port, { ...context, actorId: "owner", operation: { action: "invite", userId: "guest" } })).resolves.toBe("closed");
  });

  it("replays a persisted permission change after the Discord request fails", async () => {
    const hq = fixture("hq", ["hq-staff", "owner", "guest"]);
    await service().start(hq.port, input);
    hq.channel.permissionOverwrites.edit.mockRejectedValueOnce(new Error("Discord failed"));
    const operation = { action: "invite", userId: "guest" } as const;
    await expect(service().operate(hq.port, {
      guildId: "hq", channelId: hq.channel.id, actorId: "owner", operation,
    })).rejects.toThrow("Discord failed");
    expect((await store.find(input.id))?.pending).toEqual(operation);
    await service().recover(hq.port, "hq");
    expect(await store.find(input.id)).toMatchObject({
      pending: null, viewers: expect.arrayContaining([{ id: "guest", reason: "invited" }]),
    });
  });

  it("uses the strictest enabled Consult threshold for the runtime's departments", () => {
    const department = (enabled: boolean, approver_min_role: string) => ({ settings_json: JSON.stringify({ private: { enabled, approver_min_role } }) });
    expect(hideoutApproverRole([])).toBe("manager");
    expect(hideoutApproverRole([department(true, "manager"), department(false, "executive")])).toBe("manager");
    expect(hideoutApproverRole([department(true, "manager"), department(true, "executive")])).toBe("executive");
  });
});
