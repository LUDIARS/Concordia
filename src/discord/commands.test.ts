import { afterEach, describe, expect, it, vi } from "vitest";
import {
  commandNamesForRegistration,
  dispatchInteraction,
  isSubsidiaryAllowedCommand,
  isSubsidiaryAllowedInteraction,
} from "./commands.js";

describe("Discord command registration", () => {
  afterEach(() => {
    vi.unstubAllGlobals();
  });

  it("registers only the allowed commands for subsidiary guilds", () => {
    // /spawn は子会社では出さない (2026-09-02 neco 指示: 起動は Session forum 一本)。
    // /consult は子会社の相談窓口として出す (2026-10-01、 tech-consultation.md §6)。
    // /bug は本社・子会社の両方に出す (2026-10-02、 bug-bounty.md §3)。
    // /patrol は子会社のサーバー管理者が巡回チャットを設定する口で、 子会社にだけ出す (2026-10-15)。
    expect(commandNamesForRegistration({ subsidiary: true }).sort()).toEqual([
      "backlog", "budget", "bug", "ch_name", "consult", "hideout", "patrol", "team-goal", "team-role", "バックログに追加",
    ]);
    expect(commandNamesForRegistration()).toContain("bug");
    expect(commandNamesForRegistration()).not.toContain("patrol");
    expect(isSubsidiaryAllowedCommand("reward")).toBe(false);
    expect(isSubsidiaryAllowedCommand("ch_name")).toBe(true);
    expect(isSubsidiaryAllowedCommand("spawn")).toBe(false);
    expect(isSubsidiaryAllowedCommand("end-session")).toBe(false);
    expect(isSubsidiaryAllowedCommand("ex-run")).toBe(false);
  });

  it("keeps the full command set for head-office guilds", () => {
    const names = commandNamesForRegistration();
    expect(names).toContain("cc-skill");
    expect(names).toContain("rv-prs");
    expect(names).toContain("co-handover");
    expect(names).toContain("spawn");
    expect(names).toContain("project-code");
    expect(names).toContain("ch_name");
    expect(names).toContain("team-role");
    expect(names).toContain("team-goal");
    expect(names).toContain("ex-run");
    expect(names).toContain("ex-reboot");
    expect(names).toContain("co-go-and-go");
    // plan / vibes の切替は撤廃した (spec/feature/session-fragment.md)
    expect(names).not.toContain("co-mode");
    expect(names).toContain("co-doctor");
    expect(names).not.toContain("skill");
    expect(names.length).toBeGreaterThan(1);
  });

  it.each(["ctrl:spawn:codex", "ctrl:end-session"]) (
    "rejects subsidiary control interaction %s before dispatch",
    async (customId) => {
      const reply = vi.fn(async () => undefined);
      const interaction = {
        type: 3,
        customId,
        isAutocomplete: () => false,
        isRepliable: () => true,
        isButton: () => false,
        reply,
      };
      await dispatchInteraction(interaction as never, {
        subsidiaryId: "sub-1",
        log: { info: vi.fn(), warn: vi.fn() },
      } as never);
      expect(reply).toHaveBeenCalledWith(expect.objectContaining({ ephemeral: true }));
      expect(isSubsidiaryAllowedInteraction(interaction as never)).toBe(false);
    },
  );

  it.each([
    { userId: "", customId: undefined, label: "missing slash actor" },
    { userId: "discord-denied", customId: undefined, label: "unauthorized slash actor" },
    { userId: "discord-denied", customId: "ctrl:spawn-modal:codex", label: "unauthorized control-modal actor" },
  ])("rejects $label before spawn dispatch", async ({ userId, customId }) => {
    const reply = vi.fn(async () => undefined);
    const interaction = {
      type: customId ? 5 : 2,
      commandName: customId ? undefined : "spawn",
      customId,
      user: { id: userId },
      isAutocomplete: () => false,
      isRepliable: () => true,
      isChatInputCommand: () => !customId,
      isButton: () => false,
      isModalSubmit: () => Boolean(customId),
      reply,
    };
    await dispatchInteraction(interaction as never, {
      isLaunchUserAllowed: (id: string) => id === "discord-allowed",
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
      ephemeral: true,
    }));
  });

  it.each([
    { delivered: true, expected: "持ち主に依頼として伝えました" },
    { delivered: false, expected: "持ち主に伝えられなかった" },
  ])("forwards a non-owner /spawn to the owner as a request (delivered=$delivered)", async ({ delivered, expected }) => {
    const reply = vi.fn(async () => undefined);
    const notifyOwnerRequest = vi.fn(async () => delivered);
    const interaction = {
      type: 2,
      commandName: "spawn",
      channelId: "channel-1",
      user: { id: "discord-other" },
      options: { data: [{ name: "task", value: "README を直して" }] },
      isAutocomplete: () => false,
      isRepliable: () => true,
      isChatInputCommand: () => true,
      isButton: () => false,
      isModalSubmit: () => false,
      reply,
    };
    await dispatchInteraction(interaction as never, {
      isLaunchUserAllowed: (id: string) => id === "discord-owner",
      notifyOwnerRequest,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(notifyOwnerRequest).toHaveBeenCalledWith({
      platform: "discord",
      requesterId: "discord-other",
      action: "/spawn による起動",
      whereId: "channel-1",
      detail: "task: README を直して",
    });
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining(expected), ephemeral: true }));
  });

  const bountyModal = (overrides: Record<string, unknown> = {}) => ({
    type: 5,
    id: "1422334455",
    customId: "bounty:modal:report",
    guildId: "77777",
    channelId: "88888",
    user: { id: "905235114026467350" },
    fields: { getTextInputValue: (id: string) => (id === "what_happened" ? "壊れている" : "") },
    channel: { send: vi.fn(async () => undefined) },
    isAutocomplete: () => false,
    isRepliable: () => true,
    isChatInputCommand: () => false,
    isButton: () => false,
    isModalSubmit: () => true,
    isStringSelectMenu: () => false,
    reply: vi.fn(async () => undefined),
    deferReply: vi.fn(async () => undefined),
    editReply: vi.fn(async () => undefined),
    ...overrides,
  });

  it.each([null, "sub-1"])("routes the bug report modal to the intake for company %s", async (subsidiaryId) => {
    const submit = vi.fn(async () => ({
      ok: true as const,
      created: true,
      receipt: { report_id: "br_abc", status: "received", project: null, missing: [], reporter: "匿名", has_recipient: true },
    }));
    const interaction = bountyModal();
    await dispatchInteraction(interaction as never, {
      subsidiaryId,
      bounty: { submit, log: { info: vi.fn(), warn: vi.fn() } },
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(submit).toHaveBeenCalledWith(expect.objectContaining({ clientKey: "1422334455", userId: "905235114026467350" }));
    expect(interaction.deferReply).toHaveBeenCalledWith({ ephemeral: true });
    expect(interaction.channel.send).toHaveBeenCalledWith({
      content: "バグ報告 `br_abc` を受け付けました (対象: 未特定)。", allowedMentions: { parse: [] },
    });
  });

  it("answers the bug report modal when the Bot is not wired for bug reports", async () => {
    const interaction = bountyModal();
    await dispatchInteraction(interaction as never, { log: { info: vi.fn(), warn: vi.fn() } } as never);
    expect(interaction.reply).toHaveBeenCalledWith({ content: "バグ報告はこの Bot で使えません。", ephemeral: true });
  });

  it("does not expose /spawn autocomplete choices to an unauthorized user", async () => {
    const respond = vi.fn(async () => undefined);
    const interaction = {
      type: 4,
      commandName: "spawn",
      user: { id: "discord-denied" },
      isAutocomplete: () => true,
      isRepliable: () => false,
      isChatInputCommand: () => false,
      isButton: () => false,
      isModalSubmit: () => false,
      isStringSelectMenu: () => false,
      respond,
    };
    await dispatchInteraction(interaction as never, {
      isLaunchUserAllowed: () => false,
      memoria: { listOpenTasks: vi.fn() },
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(respond).toHaveBeenCalledWith([]);
  });

  const slash = (commandName: string, userId: string, reply: () => Promise<undefined>) => ({
    type: 2,
    commandName,
    user: { id: userId },
    isAutocomplete: () => false,
    isRepliable: () => true,
    isChatInputCommand: () => true,
    isButton: () => false,
    isModalSubmit: () => false,
    isStringSelectMenu: () => false,
    reply,
  });

  it("guards /project-code add but keeps its read-only list available", async () => {
    const denied = vi.fn(async () => undefined);
    await dispatchInteraction({
      ...slash("project-code", "discord-denied", denied),
      options: { getSubcommand: () => "add" },
    } as never, {
      // 起動はヒラ社員にも開いているが、 登録は起動とは別の運用権限 (session_control)。
      isLaunchUserAllowed: () => true,
      isSessionControlUserAllowed: () => false,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(denied).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
      ephemeral: true,
    }));

    const listed = vi.fn(async () => undefined);
    const fetchMock = vi.fn(async () => ({
      ok: true,
      status: 200,
      text: async () => JSON.stringify({ project_codes: [] }),
    }));
    vi.stubGlobal("fetch", fetchMock);
    await dispatchInteraction({
      ...slash("project-code", "discord-denied", listed),
      options: { getSubcommand: () => "list" },
    } as never, {
      concordiaUrl: "http://concordia",
      isLaunchUserAllowed: () => false,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(fetchMock).toHaveBeenCalledWith(
      "http://concordia/v1/project-codes",
      expect.objectContaining({ method: "GET" }),
    );
    expect(listed).toHaveBeenCalledWith(expect.objectContaining({ ephemeral: true }));
  });

  // 社員名簿の役職ゲート (spec/feature/staff-roster.md §3)。 capability ごとに別の判定関数を
  // 引くこと、 未注入なら deny (fail-closed) になることを固定する。
  it.each([
    { commandName: "end-session", deny: "持ち主だけが行えます" },
    { commandName: "co-relictor", deny: "持ち主だけが行えます" },
    { commandName: "co-handover", deny: "持ち主だけが行えます" },
    { commandName: "ex-run", deny: "持ち主だけが行えます" },
    { commandName: "ex-reboot", deny: "持ち主だけが行えます" },
  ])("denies /$commandName when only spawn permission is granted", async ({ commandName, deny }) => {
    const reply = vi.fn(async () => undefined);
    await dispatchInteraction(slash(commandName, "discord-allowed", reply) as never, {
      // spawn だけ許可された 管理職 相当。 end-session / キルスイッチは別 capability。
      isLaunchUserAllowed: () => true,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining(deny),
      ephemeral: true,
    }));
  });

  it.each(["co-relictor", "co-handover"])(
    "denies /%s when only session-end permission is granted",
    async (commandName) => {
      const reply = vi.fn(async () => undefined);
      await dispatchInteraction(slash(commandName, "discord-allowed", reply) as never, {
        isLaunchUserAllowed: () => false,
        isSessionEndUserAllowed: () => true,
        log: { info: vi.fn(), warn: vi.fn() },
      } as never);
      expect(reply).toHaveBeenCalledWith(expect.objectContaining({
        content: expect.stringContaining("持ち主だけが行えます"),
        ephemeral: true,
      }));
    },
  );

  it("allows /co-handover only with both permissions and encodes the session path", async () => {
    const reply = vi.fn(async () => undefined);
    const followUp = vi.fn(async () => undefined);
    const fetchMock = vi.fn(async () => ({
      ok: true,
      status: 200,
      text: async () => JSON.stringify({ ok: true }),
    }));
    vi.stubGlobal("fetch", fetchMock);

    await dispatchInteraction({
      ...slash("co-handover", "discord-allowed", reply),
      channelId: "session-channel",
      followUp,
    } as never, {
      concordiaUrl: "http://concordia",
      sessionChannelsRepo: {
        findByChannelId: () => ({ row_id: 1, session_id: "session/with space", channel_id: "session-channel" }),
      },
      isLaunchUserAllowed: () => true,
      isSessionEndUserAllowed: () => true,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);

    expect(fetchMock).toHaveBeenCalledWith(
      "http://concordia/v1/sessions/session%2Fwith%20space/handover",
      expect.objectContaining({ method: "POST" }),
    );
    expect(followUp).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("次のセッションを起動しました"),
      ephemeral: true,
    }));
  });

  it("denies the kill switch for 管理職 and allows it only for 執行役員 checks", async () => {
    const denied = vi.fn(async () => undefined);
    await dispatchInteraction(slash("ex-run", "manager", denied) as never, {
      isSessionEndUserAllowed: () => true,
      isKillSwitchUserAllowed: (id: string) => id === "executive",
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(denied).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
    }));
  });

  it("denies privileged control-panel selects when no checker is injected (fail-closed)", async () => {
    const reply = vi.fn(async () => undefined);
    const interaction = {
      type: 3,
      customId: "ctrl:end-session:pick",
      user: { id: "discord-allowed" },
      isAutocomplete: () => false,
      isRepliable: () => true,
      isChatInputCommand: () => false,
      isButton: () => false,
      isModalSubmit: () => false,
      isStringSelectMenu: () => true,
      reply,
    };
    await dispatchInteraction(interaction as never, {
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
      ephemeral: true,
    }));
  });

  it("denies plan decisions when manager authorization is not wired", async () => {
    const reply = vi.fn(async () => undefined);
    const interaction = {
      type: 3,
      customId: "dirplan:approve:case-1:1",
      user: { id: "discord-user" },
      isAutocomplete: () => false,
      isRepliable: () => true,
      isChatInputCommand: () => false,
      isButton: () => true,
      isModalSubmit: () => false,
      isStringSelectMenu: () => false,
      reply,
    };
    await dispatchInteraction(interaction as never, {
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
      ephemeral: true,
    }));
  });

  // 起動を承認なしでヒラ社員に開いても (2026-10-03)、 effort の変更は起動とは別の運用権限
  // (session_control, 管理職以上) のまま。 起動の許可だけでは通さない。
  it("denies /co-effort to a user who may only spawn", async () => {
    const reply = vi.fn(async () => undefined);
    await dispatchInteraction(slash("co-effort", "discord-staff", reply) as never, {
      isLaunchUserAllowed: () => true,
      isSessionControlUserAllowed: () => false,
      log: { info: vi.fn(), warn: vi.fn() },
    } as never);
    expect(reply).toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("持ち主だけが行えます"),
      ephemeral: true,
    }));
  });
});
