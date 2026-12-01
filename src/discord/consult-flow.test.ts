import { ChannelType } from "discord.js";
import type { ButtonInteraction, ChatInputCommandInteraction, ModalSubmitInteraction } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { PrivateConsultationService } from "../consultation/private-consultation-service.js";
import { DepartmentsRepo } from "../db/departments-repo.js";
import { PrivateConsultationsRepo } from "../db/private-consultations-repo.js";
import { DepartmentSettingsSchema } from "../departments/settings.js";
import {
  handleConsultApproval,
  handleConsultLifecycle,
  handleConsultMembership,
  handleConsultModalSubmit,
  handleConsultWrap,
  type ConsultFlowDeps,
} from "./consult-flow.js";

function setup(options: { launchers?: string[]; createFails?: boolean } = {}) {
  const db = makeTestDb();
  const departments = new DepartmentsRepo(db);
  const store = new PrivateConsultationsRepo(db);
  const department = departments.create({
    subsidiary_id: null,
    name: "技術相談課",
    slug: "tech-consulting",
    settings: DepartmentSettingsSchema.parse({ private: { enabled: true } }),
  });
  const launchers = new Set(options.launchers ?? ["900"]);
  const service = new PrivateConsultationService({
    store,
    department: (id) => departments.find(id),
    approvers: () => ["900"],
    canLaunch: (userId) => launchers.has(userId),
    isProjectless: () => true,
  });
  const sent: Array<Record<string, unknown>> = [];
  const created: Array<Record<string, unknown>> = [];
  const channel = {
    id: "chan-1",
    type: ChannelType.GuildText,
    send: vi.fn(async (message: Record<string, unknown>) => { sent.push(message); }),
    permissionOverwrites: { edit: vi.fn(async () => undefined), delete: vi.fn(async () => undefined), cache: new Map() },
  };
  let categoryId: string | null = null;
  const guild = {
    id: "guild-1",
    client: { user: { id: "bot-1" } },
    roles: { everyone: { id: "everyone-role" } },
    channels: {
      cache: { find: () => undefined },
      fetch: vi.fn(async () => null),
      create: vi.fn(async (input: Record<string, unknown>) => {
        created.push(input);
        if (input.type === ChannelType.GuildCategory) return { id: "cat-1", type: ChannelType.GuildCategory };
        if (options.createFails) throw new Error("Missing Permissions");
        return channel;
      }),
    },
  };
  const spawn = vi.fn(async () => ({ ok: true as const }));
  const deps: ConsultFlowDeps = {
    service,
    store,
    runtimeSubsidiaryId: null,
    categoryStore: { categoryId: () => categoryId, setCategoryId: (id) => { categoryId = id; } },
    spawn,
    now: () => new Date("2026-09-30T00:00:00Z"),
    log: { info: vi.fn(), warn: vi.fn() },
  };
  return { deps, store, department, guild, channel, sent, created, spawn };
}

function modal(guild: unknown, departmentId: string, userId = "111") {
  const values: Record<string, string> = { topic: "評価の伝え方", skill_level: "初級", role_title: "マネージャー", purpose: "" };
  const replies: Array<Record<string, unknown>> = [];
  const interaction = {
    customId: `consult:modal:${departmentId}`,
    guild,
    user: { id: userId, displayName: "neco" },
    fields: { getTextInputValue: (id: string) => values[id] ?? "" },
    reply: vi.fn(async (message: Record<string, unknown>) => { replies.push(message); }),
    deferReply: vi.fn(async () => undefined),
    editReply: vi.fn(async (message: Record<string, unknown>) => { replies.push(message); }),
  } as unknown as ModalSubmitInteraction;
  return { interaction, replies };
}

describe("handleConsultModalSubmit", () => {
  it("creates a closed channel and launches when the requester may launch", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    await handleConsultModalSubmit(interaction, ctx.deps);

    const channelRequest = ctx.created.find((c) => c.type === ChannelType.GuildText)!;
    expect(channelRequest.name).toMatch(/^相談-20260930-/);
    expect((channelRequest.permissionOverwrites as Array<{ id: string }>).map((o) => o.id))
      .toEqual(["everyone-role", "111", "900", "bot-1"]);
    const consultation = ctx.store.findByChannel("chan-1")!;
    expect(consultation.status).toBe("open");
    expect(ctx.spawn).toHaveBeenCalledWith(expect.objectContaining({
      channelId: "chan-1",
      guildId: "guild-1",
      intake: { topic: "評価の伝え方", skill_level: "初級", role_title: "マネージャー", purpose: "" },
    }));
    expect(ctx.sent[0]).not.toHaveProperty("components");
    // 権限者は表示も通知もしない (2026-10-02)。 メンションは相談者本人だけ。
    expect(String(ctx.sent[0]!.content)).not.toContain("<@900>");
    expect(ctx.sent[0]!.allowedMentions).toEqual({ users: ["111"] });
    // 2 通目に相談内容 (部署・オプション・知りたいこと) を残す。 メンションは鳴らさない (2026-10-13 依頼)。
    const recap = String(ctx.sent[1]!.content);
    expect(recap.startsWith("📝 **相談内容**")).toBe(true);
    expect(recap).toContain(`**部署**: ${ctx.department.name}`);
    expect(recap).toContain("**技術レベル**: 初級");
    expect(recap).toContain("**役職**: マネージャー");
    expect(recap).toContain("**目的**: 未入力");
    expect(recap).toContain("評価の伝え方");
    expect(ctx.sent[1]!.allowedMentions).toEqual({ parse: [] });
    expect(String(replies.at(-1)?.content)).toContain("セッションを起動しました");
  });

  it("replaces the typed role with the one from the requester's Discord roles (SPEC-CONSULT-ROLE-SOURCE)", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const memberRoleTitle = vi.fn(() => "プランナー");
    ctx.deps.memberRoleTitle = memberRoleTitle;
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    expect(memberRoleTitle).toHaveBeenCalledWith(ctx.department.id, undefined);
    expect(ctx.spawn).toHaveBeenCalledWith(expect.objectContaining({
      intake: expect.objectContaining({ role_title: "プランナー" }),
    }));
  });

  it("refuses an unreadable typed role before creating a channel", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    (interaction.fields as { getTextInputValue(id: string): string }).getTextInputValue = (id) =>
      ({ topic: "評価の伝え方", skill_level: "初級", role_title: "ロボット" })[id] ?? "";
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(replies[0]).toMatchObject({ ephemeral: true });
    expect(String(replies[0]!.content)).toContain("役職を読み取れませんでした");
    expect(ctx.created).toHaveLength(0);
    expect(ctx.spawn).not.toHaveBeenCalled();
  });

  const typed = (interaction: ModalSubmitInteraction, values: Record<string, string>) => {
    (interaction.fields as { getTextInputValue(id: string): string }).getTextInputValue = (id) => values[id] ?? "";
  };

  it("judges the level from the public page when none is typed (SPEC-CONSULT-SKILL-SOURCE)", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const assess = vi.fn(async () => "中級");
    ctx.deps.skill = { defaults: () => null, assess };
    const { interaction } = modal(ctx.guild, ctx.department.id);
    typed(interaction, { topic: "集約", role_title: "エンジニア", profile_url: "https://github.com/someone/repo" });
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(assess).toHaveBeenCalledWith("111", { github: "https://github.com/someone" });
    expect(ctx.spawn).toHaveBeenCalledWith(expect.objectContaining({
      intake: expect.objectContaining({ skill_level: "中級" }),
    }));
    expect(interaction.deferReply).toHaveBeenCalledTimes(1);
  });

  it("asks the requester for the level before creating a channel when it cannot be judged", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    ctx.deps.skill = { defaults: () => null, assess: vi.fn(async () => null) };
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    typed(interaction, { topic: "集約", role_title: "エンジニア" });
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(String(replies.at(-1)?.content)).toContain("技術レベルを判定できませんでした");
    expect(ctx.created).toHaveLength(0);
    expect(ctx.spawn).not.toHaveBeenCalled();
  });

  it("keeps a typed level, but judges a newly added page when the pre-filled level is untouched", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const assess = vi.fn(async () => "上級");
    ctx.deps.skill = { defaults: () => ({ skill_level: "初級" }), assess };
    const own = modal(ctx.guild, ctx.department.id).interaction;
    typed(own, { topic: "集約", role_title: "エンジニア", skill_level: "中級" });
    await handleConsultModalSubmit(own, ctx.deps);
    expect(assess).not.toHaveBeenCalled();
    expect(ctx.spawn).toHaveBeenLastCalledWith(expect.objectContaining({
      intake: expect.objectContaining({ skill_level: "中級" }),
    }));
    const next = setup({ launchers: ["900", "111"] });
    next.deps.skill = ctx.deps.skill;
    const added = modal(next.guild, next.department.id).interaction;
    typed(added, { topic: "集約", role_title: "エンジニア", skill_level: "初級", profile_url: "https://example.com/me" });
    await handleConsultModalSubmit(added, next.deps);
    expect(next.spawn).toHaveBeenLastCalledWith(expect.objectContaining({
      intake: expect.objectContaining({ skill_level: "上級" }),
    }));
  });

  it("waits for an approver when the requester cannot launch", async () => {
    const ctx = setup();
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(ctx.spawn).not.toHaveBeenCalled();
    expect(ctx.sent[0]).toHaveProperty("components");
    expect(String(replies.at(-1)?.content)).toContain("承認後");
  });

  it("answers only to the requester when the department refuses", async () => {
    const ctx = setup();
    const { interaction, replies } = modal(ctx.guild, "dept_missing");
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(replies[0]).toMatchObject({ ephemeral: true, content: "部署が見つかりません。" });
    expect(ctx.created).toHaveLength(0);
  });

  it("drops approvers who are not in the guild before creating the channel (subsidiary guild)", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    ctx.deps.viewerCandidates = vi.fn(async () => []);
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    const channelRequest = ctx.created.find((c) => c.type === ChannelType.GuildText)!;
    expect((channelRequest.permissionOverwrites as Array<{ id: string }>).map((o) => o.id))
      .toEqual(["everyone-role", "111", "bot-1"]);
  });

  it("refuses without creating a channel when the guild members cannot be checked", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    ctx.deps.viewerCandidates = vi.fn(async () => { throw new Error("rate limited"); });
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(replies[0]).toMatchObject({ ephemeral: true });
    expect(ctx.created).toHaveLength(0);
    expect(ctx.store.findByChannel("chan-1")).toBeNull();
  });

  it("refuses before creating a channel when the requester's monthly budget is used up (usage-budgets.md §5)", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    ctx.deps.budgetCheck = vi.fn(async () => ({ allowed: false, notice: "あなたの今月の予算を使い切りました" }));
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(replies[0]).toMatchObject({ ephemeral: true, content: "あなたの今月の予算を使い切りました" });
    expect(ctx.created).toHaveLength(0);
  });

  it("closes the consultation when the channel cannot be created", async () => {
    const ctx = setup({ createFails: true });
    const { interaction, replies } = modal(ctx.guild, ctx.department.id);
    await handleConsultModalSubmit(interaction, ctx.deps);
    expect(String(replies.at(-1)?.content)).toContain("チャンネルを作れませんでした");
    expect(ctx.spawn).not.toHaveBeenCalled();
  });
});

describe("handleConsultApproval", () => {
  it("launches after an approver with launch rights presses the button", async () => {
    const ctx = setup();
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    const consultation = ctx.store.findByChannel("chan-1")!;
    const button = {
      customId: `consult:approve:${consultation.id}`,
      guild: ctx.guild,
      user: { id: "900" },
      reply: vi.fn(async () => undefined),
      update: vi.fn(async () => undefined),
      followUp: vi.fn(async () => undefined),
    } as unknown as ButtonInteraction;
    await handleConsultApproval(button, ctx.deps);
    expect(ctx.spawn).toHaveBeenCalledWith(expect.objectContaining({ channelId: "chan-1" }));
    expect(ctx.store.find(consultation.id)?.approved_by).toBe("900");
  });
});

describe("handleConsultMembership", () => {
  it("invites through the requester and rejects outsiders (CC-CONSULT-INV-02)", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    const command = (actorId: string) => {
      const replies: Array<Record<string, unknown>> = [];
      const interaction = {
        channelId: "chan-1",
        channel: ctx.channel,
        user: { id: actorId },
        options: { getUser: () => ({ id: "333", bot: false }) },
        reply: vi.fn(async (message: Record<string, unknown>) => { replies.push(message); }),
      } as unknown as ChatInputCommandInteraction;
      return { interaction, replies };
    };
    const outsider = command("555");
    await handleConsultMembership(outsider.interaction, ctx.deps, "invite");
    expect(outsider.replies[0]).toMatchObject({ ephemeral: true });
    expect(ctx.channel.permissionOverwrites.edit).not.toHaveBeenCalled();

    const requester = command("111");
    await handleConsultMembership(requester.interaction, ctx.deps, "invite");
    expect(ctx.channel.permissionOverwrites.edit).toHaveBeenCalledWith("333", expect.objectContaining({ ViewChannel: true }), expect.anything());
    expect(String(requester.replies[0]?.content)).toContain("閲覧者に加えました");
  });
});

describe("handleConsultWrap", () => {
  function wrap(ctx: ReturnType<typeof setup>, actorId: string) {
    const replies: Array<Record<string, unknown>> = [];
    const interaction = {
      channelId: "chan-1",
      user: { id: actorId, displayName: "neco" },
      reply: vi.fn(async (message: Record<string, unknown>) => { replies.push(message); }),
    } as unknown as ChatInputCommandInteraction;
    return { interaction, replies };
  }

  it("asks the running session for a proposal on behalf of the requester or an approver", async () => {
    const ctx = setup({ launchers: ["900", "111"] });
    const requestProposal = vi.fn(async () => ({ ok: true as const }));
    ctx.deps.requestProposal = requestProposal;
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    const consultation = ctx.store.findByChannel("chan-1")!;

    const before = wrap(ctx, "111");
    await handleConsultWrap(before.interaction, ctx.deps);
    expect(String(before.replies[0]?.content)).toContain("動いていない");

    ctx.store.setSession(consultation.id, "sess-1");
    const outsider = wrap(ctx, "555");
    await handleConsultWrap(outsider.interaction, ctx.deps);
    expect(requestProposal).not.toHaveBeenCalled();

    const approver = wrap(ctx, "900");
    await handleConsultWrap(approver.interaction, ctx.deps);
    expect(requestProposal).toHaveBeenCalledWith({ sessionId: "sess-1", actorUserId: "900", actorLabel: "neco" });
    expect(approver.replies[0]).toMatchObject({ ephemeral: true });
  });
});

describe("handleConsultLifecycle (2026-10-06 neco 指示: チャンネルは残し、本人が再開・削除する)", () => {
  async function closedConsultation() {
    const ctx = setup({ launchers: ["900", "111"] });
    await handleConsultModalSubmit(modal(ctx.guild, ctx.department.id).interaction, ctx.deps);
    const consultation = ctx.store.findByChannel("chan-1")!;
    ctx.deps.service.close(consultation.id);
    ctx.spawn.mockClear();
    const deleteChannel = vi.fn(async () => undefined);
    ctx.guild.channels.fetch = vi.fn(async () => ({ ...ctx.channel, delete: deleteChannel })) as never;
    return { ...ctx, id: consultation.id, deleteChannel };
  }
  const button = (guild: unknown, customId: string, userId: string) => ({
    customId,
    guild,
    user: { id: userId, displayName: "neco" },
    reply: vi.fn(async () => undefined),
    update: vi.fn(async () => undefined),
    followUp: vi.fn(async () => undefined),
  });

  it("resumes the session in the same channel for the requester only", async () => {
    const ctx = await closedConsultation();
    const outsider = button(ctx.guild, `consult:resume:${ctx.id}`, "900");
    await handleConsultLifecycle(outsider as unknown as ButtonInteraction, ctx.deps);
    expect(outsider.reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("相談者本人") }));
    expect(ctx.spawn).not.toHaveBeenCalled();

    const owner = button(ctx.guild, `consult:resume:${ctx.id}`, "111");
    await handleConsultLifecycle(owner as unknown as ButtonInteraction, ctx.deps);
    expect(ctx.spawn).toHaveBeenCalledWith(expect.objectContaining({ channelId: "chan-1" }));
    expect(ctx.store.find(ctx.id)?.status).toBe("open");
  });

  it("closes again and re-offers the buttons when the resumed launch fails", async () => {
    const ctx = await closedConsultation();
    ctx.spawn.mockResolvedValueOnce({ ok: false, error: "spawn_failed" } as never);
    const owner = button(ctx.guild, `consult:resume:${ctx.id}`, "111");
    await handleConsultLifecycle(owner as unknown as ButtonInteraction, ctx.deps);
    expect(ctx.store.find(ctx.id)?.status).toBe("closed");
    expect(owner.followUp).toHaveBeenCalledWith(expect.objectContaining({ components: expect.any(Array) }));
  });

  it("deletes the channel for the requester, and refuses someone outside the consultation", async () => {
    const ctx = await closedConsultation();
    await handleConsultLifecycle(button(ctx.guild, `consult:delete:${ctx.id}`, "222") as unknown as ButtonInteraction, ctx.deps);
    expect(ctx.deleteChannel).not.toHaveBeenCalled();
    await handleConsultLifecycle(button(ctx.guild, `consult:delete:${ctx.id}`, "111") as unknown as ButtonInteraction, ctx.deps);
    expect(ctx.deleteChannel).toHaveBeenCalledTimes(1);
    expect(ctx.store.find(ctx.id)?.channel_deleted_at).not.toBeNull();
  });

  it("lets an approver (管理者) delete the channel (2026-10-06 neco 指示)", async () => {
    const ctx = await closedConsultation();
    await handleConsultLifecycle(button(ctx.guild, `consult:delete:${ctx.id}`, "900") as unknown as ButtonInteraction, ctx.deps);
    expect(ctx.deleteChannel).toHaveBeenCalledTimes(1);
  });
});
