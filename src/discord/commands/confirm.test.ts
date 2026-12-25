import { afterEach, describe, expect, it, vi } from "vitest";
import type { DiscordCommandDeps } from "../command-port.js";
import confirmCommand from "./confirm.js";

afterEach(() => { vi.unstubAllGlobals(); });

function interaction(sub: string) {
  return {
    user: { id: "42" },
    deferReply: vi.fn(async () => {}),
    editReply: vi.fn(async (_reply: { content: string }) => {}),
    options: { getSubcommand: () => sub, getString: (name: string) => name === "service" ? "rv" : null },
  };
}

async function run(sub: string, isMergeUserAllowed?: (userId: string) => boolean) {
  const fetcher = vi.fn(async () => new Response(JSON.stringify({ ok: true, message: "起動しました", confirms: [] })));
  vi.stubGlobal("fetch", fetcher);
  const target = interaction(sub);
  await confirmCommand.execute(target as never, { concordiaUrl: "http://concordia", isMergeUserAllowed } as DiscordCommandDeps);
  return { fetcher, reply: target.editReply.mock.calls[0]![0].content };
}

describe("/confirm", () => {
  it("start は merge_pr を持つ人だけが使える", async () => {
    for (const allowed of [undefined, () => false]) {
      const denied = await run("start", allowed);
      expect(denied.fetcher).not.toHaveBeenCalled();
      expect(denied.reply).toContain("merge_pr");
    }
    const accepted = await run("start", (id) => id === "42");
    expect(accepted.reply).toBe("起動しました");
    expect(JSON.parse(String((accepted.fetcher.mock.calls[0] as unknown as [string, RequestInit])[1].body))).toMatchObject({ service: "rv", session_id: "discord:42" });
  });

  it("list は誰でも読める", async () => {
    expect((await run("list")).reply).toContain("確認待ちの変更はありません");
  });
});
