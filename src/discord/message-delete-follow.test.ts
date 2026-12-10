import { EventEmitter } from "node:events";
import { Events, type Client } from "discord.js";
import { describe, expect, it, vi } from "vitest";

import {
  attachMessageDeleteFollow, followDeletedMessages, fromBulkDelete, fromSingleDelete, type MessageDeleteFollowDeps,
} from "./message-delete-follow.js";

const GUILD = "900000000000000001";
const OTHER_GUILD = "900000000000000002";
const CHANNEL = "800000000000000001";

const zero = { chat_messages: 0, session_messages: 0, session_events: 0, conversation_inputs: 0, discord_message_map: 0 };

function deps(overrides: Partial<MessageDeleteFollowDeps> = {}): MessageDeleteFollowDeps & { infos: string[]; warns: string[] } {
  const infos: string[] = [];
  const warns: string[] = [];
  return {
    inScope: (guildId) => guildId === GUILD,
    isStopped: () => false,
    redact: vi.fn(() => ({ ...zero, chat_messages: 1 })),
    log: { info: (m) => infos.push(m), warn: (m) => warns.push(m) },
    infos,
    warns,
    ...overrides,
  };
}

describe("message delete follow", () => {
  it("turns single and bulk deletes into per-channel redaction units", () => {
    expect(fromSingleDelete({ id: "1", channelId: CHANNEL, guildId: GUILD })).toEqual({ guildId: GUILD, channelId: CHANNEL, messageIds: ["1"] });
    expect(fromBulkDelete([
      { id: "1", channelId: CHANNEL, guildId: GUILD },
      { id: "2", channelId: CHANNEL, guildId: GUILD },
    ])).toEqual([{ guildId: GUILD, channelId: CHANNEL, messageIds: ["1", "2"] }]);
  });

  it("redacts deletes in its own guild and logs counts without message ids", async () => {
    const d = deps();
    await followDeletedMessages(d, { guildId: GUILD, channelId: CHANNEL, messageIds: ["777000000000000001"] });
    expect(d.redact).toHaveBeenCalledWith({ channelId: CHANNEL, messageIds: ["777000000000000001"] });
    expect(d.infos).toHaveLength(1);
    expect(d.infos[0]).not.toContain("777000000000000001");
  });

  it("ignores other guilds and a stopped gateway", async () => {
    const d = deps();
    await followDeletedMessages(d, { guildId: OTHER_GUILD, channelId: CHANNEL, messageIds: ["1"] });
    await followDeletedMessages({ ...d, isStopped: () => true }, { guildId: GUILD, channelId: CHANNEL, messageIds: ["1"] });
    expect(d.redact).not.toHaveBeenCalled();
  });

  it("logs a failure instead of throwing into the gateway", async () => {
    const d = deps({ redact: vi.fn(() => { throw new Error("database is locked"); }) });
    expect(await followDeletedMessages(d, { guildId: GUILD, channelId: CHANNEL, messageIds: ["1"] })).toBeNull();
    expect(d.warns[0]).toContain("database is locked");
  });

  it("subscribes to MessageDelete and MessageBulkDelete and unsubscribes on cleanup", () => {
    const client = new EventEmitter();
    const d = deps();
    const detach = attachMessageDeleteFollow(client as unknown as Pick<Client, "on" | "off">, d);

    client.emit(Events.MessageDelete, { id: "1", channelId: CHANNEL, guildId: GUILD, partial: true });
    client.emit(Events.MessageBulkDelete, new Map([
      ["2", { id: "2", channelId: CHANNEL, guildId: GUILD }],
      ["3", { id: "3", channelId: CHANNEL, guildId: GUILD }],
    ]));
    expect(d.redact).toHaveBeenNthCalledWith(1, { channelId: CHANNEL, messageIds: ["1"] });
    expect(d.redact).toHaveBeenNthCalledWith(2, { channelId: CHANNEL, messageIds: ["2", "3"] });

    detach();
    expect(client.listenerCount(Events.MessageDelete)).toBe(0);
    expect(client.listenerCount(Events.MessageBulkDelete)).toBe(0);
  });
});
