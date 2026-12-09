import { ChannelType, type Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import type { DiscordConfigRepo } from "../db/discord-repo.js";
import type { TeamRow } from "../db/teams-repo.js";
import type { DeskRequest } from "../desk/desk-request-policy.js";
import { startTeamAiWork } from "./team-ai-work.js";

describe("team AI forum projection", () => {
  it("claims one post across runtime replacement and archives it on Actio completion", async () => {
    vi.useFakeTimers();
    const requestKey = "team_ai_work:1:desk-1";
    const marker = "actio:8e3e5060-357d-4b0c-b5fd-5e4479698e49";
    const receiptKey = `team_ai_work_receipt:1:${marker}`;
    const state = new Map([[requestKey, "team-1"]]);
    const config = {
      all: () => Object.fromEntries(state),
      get: key => state.get(key) ?? null,
      delete: key => { state.delete(key); },
      set: (key, value) => { state.set(key, value); },
      compareAndSwap(key, expected, value) {
        if ((state.get(key) ?? null) !== expected) return false;
        if (value === null) state.delete(key);
        else state.set(key, value);
        return true;
      },
    } satisfies DiscordConfigRepo;
    let requestState: DeskRequest["state"] = "running";
    const thread = { id: "thread-1", parentId: "forum-1", isThread: () => true, archived: false, locked: false, edit: vi.fn() };
    const create = vi.fn(async () => thread);
    const forum = { type: ChannelType.GuildForum, id: "forum-1", parentId: "category-1", threads: { create } };
    const team = { id: "team-1", subsidiary_id: null, discord_category_id: "category-1" } as TeamRow;
    const input = {
      guild: { id: "1", channels: { fetch: async (id: string) => id === forum.id ? forum : thread } } as unknown as Guild,
      config,
      settings: {
        teams: { find: async () => team, findBySurfaceChannelId: async () => team, repos: async () => ["LUDIARS/Concordia"],
          surfaceChannelId: async () => forum.id, listSurfaceBindings: async () => [] },
        projects: () => [{ code: "Cc", repoOrigin: "LUDIARS/Concordia", repoPath: "/work/Cc" }],
        transaction: <T>(write: () => T) => write(),
      },
      port: { get: () => ({ id: "desk-1", state: requestState, task_reference: marker,
        requested_project: "cc", project_code: "Cc", routing_repo: "/work/Cc" }) as DeskRequest },
      log: { warn: vi.fn() },
    };
    let work = startTeamAiWork(input);
    try {
      await vi.advanceTimersByTimeAsync(0);
      expect(state.get(receiptKey)).toBe(thread.id);
      work.stop();
      work = startTeamAiWork(input);
      await vi.advanceTimersByTimeAsync(60_000);
      expect(create).toHaveBeenCalledTimes(1);
      expect(thread.edit).not.toHaveBeenCalled();
      requestState = "finished";
      await vi.advanceTimersByTimeAsync(30_000);
      expect(thread.edit).toHaveBeenCalledWith({ archived: true, locked: true });
      expect(state.has(requestKey)).toBe(false);
      expect(input.log.warn).not.toHaveBeenCalled();
    } finally {
      work.stop();
      vi.useRealTimers();
    }
  });
});
