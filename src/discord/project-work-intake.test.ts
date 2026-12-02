import { ChannelType } from "discord.js";
import { expect, it, vi } from "vitest";
import { dispatchWorkPost } from "../taskflow/project-work-dispatch.js";
import { receiveProjectWorkPost, workPostFromMessage } from "./project-work-intake.js";

vi.mock("../taskflow/project-work-dispatch.js", () => ({ dispatchWorkPost: vi.fn() }));
vi.mock("../taskflow/project-work-actions.js", () => ({
  isWorkPostChannel: (guild: string, channel: string) => guild === "1" && channel === "2",
}));

const fetchMember = vi.fn(async () => ({ roles: { cache: new Map([["1", {}], ["9", {}]]) } }));
const message = {
  guildId: "1", channelId: "2", id: "42", content: "request",
  author: { id: "3", bot: false }, webhookId: null, system: false,
  channel: { type: ChannelType.GuildText },
  guild: { members: { fetch: fetchMember } },
  editedTimestamp: null, createdTimestamp: 100,
} as unknown as Parameters<typeof workPostFromMessage>[0];

it("forwards a dedicated channel's post and edit with their Discord revisions and live member roles", async () => {
  const dispatch = vi.mocked(dispatchWorkPost);
  const roster = vi.fn(() => "staff" as const);
  await receiveProjectWorkPost({ ...message, channelId: "unconfigured" }, roster);
  await receiveProjectWorkPost(message, roster);
  await receiveProjectWorkPost({ ...message, content: "edited", editedTimestamp: 200 }, roster);
  expect(dispatch.mock.calls.map(([post]) => post)).toEqual([
    { guild: "1", channel: "2", id: "42", text: "request", revision: 100 },
    { guild: "1", channel: "2", id: "42", text: "edited", revision: 200 },
  ]);
  await expect(dispatch.mock.calls[1]![1]()).resolves.toEqual({ role: "staff", discordRoles: ["9"] });
  expect(fetchMember).toHaveBeenCalledWith({ user: "3", force: true });
  expect(roster).toHaveBeenCalledWith("3");
});

it("excludes direct, bot, webhook, system and private-thread messages", () => {
  expect(workPostFromMessage({ ...message, guildId: null })).toBeUndefined();
  expect(workPostFromMessage({ ...message, author: { ...message.author, bot: true } })).toBeUndefined();
  expect(workPostFromMessage({ ...message, webhookId: "8" })).toBeUndefined();
  expect(workPostFromMessage({ ...message, system: true })).toBeUndefined();
  expect(workPostFromMessage({ ...message, channel: { ...message.channel, type: ChannelType.PrivateThread } })).toBeUndefined();
});
