import { describe, expect, it } from "vitest";
import { makeRawTestDbPort } from "../../tests/helpers/db.js";
import { watchedChannels } from "./watched-channels.js";

describe("watched channel snapshot (spec/design/db-port.md §9)", () => {
  it("answers the synchronous routing checks from one snapshot per port that follows its own writes", async () => {
    const { port } = makeRawTestDbPort();
    const watches = watchedChannels(port);
    expect(watchedChannels(port)).toBe(watches);
    await watches.ready;
    expect(watches.has("slack", "T", "C")).toBe(false);
    await watches.change({ platform: "slack", team: "T", channel: "C" }, true);
    await watches.setAutoReceive(true);
    expect(watches.has("slack", "T", "C")).toBe(true);
    expect(watches.autoReceive()).toBe(true);
  });

  it("picks up another process's writes only when it reads again", async () => {
    const { db, port } = makeRawTestDbPort();
    const watches = watchedChannels(port);
    await watches.ready;
    db.prepare("INSERT INTO knowledge_flow_channels VALUES ('discord','G','D')").run();
    db.prepare("INSERT INTO knowledge_flow_settings(name,value) VALUES ('auto_receive','1')").run();
    expect(watches.has("discord", "G", "D")).toBe(false);
    await watches.refresh();
    expect(watches.has("discord", "G", "D")).toBe(true);
    expect(watches.autoReceive()).toBe(true);
    db.prepare("DELETE FROM knowledge_flow_channels").run();
    await watches.refresh();
    expect(watches.has("discord", "G", "D")).toBe(false);
  });
});
