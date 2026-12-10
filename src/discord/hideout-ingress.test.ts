import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { ChannelType, type Guild, type Message } from "discord.js";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { hideoutMigration } from "../db/hideout-migration.js";
import { HideoutRepo } from "../db/hideout-repo.js";
import { isHideoutChannel } from "./hideout-ingress.js";
import { readTeamDiscussionHistory } from "./team-discussion-history.js";
import { collectTeamMessage, humanDiscussionOwner } from "./team-discussion.js";

const requestId = "123456789012345678";
const room = {
  id: "room", name: `hideout-${requestId}`, parentId: "hideouts", type: ChannelType.GuildText, isThread: () => false,
};
let db: Database.Database;
let store: HideoutRepo;

beforeEach(async () => {
  db = new Database(":memory:");
  hideoutMigration.up(db);
  store = new HideoutRepo(testDbPort(db));
  await store.create({ id: requestId, guildId: "hq", requesterId: "owner", viewers: [{ id: "owner", reason: "requester" }] });
  db.exec(`CREATE TABLE teams(id TEXT, discord_category_id TEXT);
    CREATE TABLE team_surfaces(team_id TEXT, surface TEXT, channel_id TEXT);
    CREATE TABLE team_discussion_messages(message_id TEXT);
    INSERT INTO teams VALUES('team','team-category');`);
});
afterEach(() => db.close());

it("rejects pending and bound rooms and their threads before reading Discord message content", async () => {
  const isRoom = (channel: unknown, guildId = "hq") => isHideoutChannel(store, guildId, channel as Message["channel"]);
  expect(isRoom(room)).toBe(true);
  expect(isRoom(room, "other")).toBe(false);
  expect(isRoom({ ...room, name: "hideout-123456789012345679" })).toBe(false);
  await store.bindChannel(requestId, room.id);
  expect(isRoom({ ...room, name: "renamed" })).toBe(true);
  expect(isRoom({ id: "thread", parentId: room.id, parent: null, isThread: () => true })).toBe(true);
});

it("excludes regular hideout posts from both team discussion and Notion answer admission", async () => {
  await store.bindChannel(requestId, room.id);
  const message = {
    channel: room, inGuild: () => true, author: { id: "owner" }, id: "secret", content: "個人相談の内容",
  } as unknown as Message;
  expect(await collectTeamMessage(testDbPort(db), () => true, message)).toBe(false);
  expect(await humanDiscussionOwner(testDbPort(db), message)).toBeNull();
  expect(db.prepare("SELECT * FROM team_discussion_messages").all()).toEqual([]);
});

it("skips history before fetching a hideout even if it appears in a team's surface list", async () => {
  await store.bindChannel(requestId, room.id);
  db.prepare("INSERT INTO team_surfaces VALUES ('team', '企画相談', ?)").run(room.id);
  const fetch = vi.fn();
  const guild = { id: "hq", channels: { fetch } } as unknown as Guild;
  const recovered = await readTeamDiscussionHistory(testDbPort(db), guild, "team", () => false, 5,
    id => store.isChannel("hq", id, null));
  expect(recovered).toEqual([]);
  expect(fetch).not.toHaveBeenCalled();
});
