import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { RulesRepo, seedDefaultRules } from "../src/db/rules-repo.js";
import type { DbPort } from "../src/db/port/types.js";

function fresh() {
  const db = makeTestDb();
  return new RulesRepo(testDbPort(db));
}

describe("RulesRepo + seedDefaultRules", () => {
  let r: RulesRepo;
  beforeEach(() => { r = fresh(); });

  it("seeds default-tick once with 5-min interval", async () => {
    await seedDefaultRules(r);
    await seedDefaultRules(r); // 二回目は no-op
    const list = await r.list();
    expect(list).toHaveLength(1);
    expect(list[0].id).toBe("default-tick");
    expect(list[0].trigger_type).toBe("tick");
    expect(list[0].tick_sec).toBe(300);
    expect(list[0].cooldown_sec).toBe(300);
    expect(list[0].enabled).toBe(1);
  });

  it("re-seeds (UPDATE) default-tick instructions when system rule is stale", async () => {
    await seedDefaultRules(r);
    // 古い instructions / cooldown を直接 DB に書き込んで drift を再現
    const db = (r as unknown as { db: DbPort }).db;
    await db.exec(
      `UPDATE rules SET instructions = ?, cooldown_sec = ?, description = ? WHERE id = ?`,
      ["OLD instructions", 60, "OLD description", "default-tick"],
    );

    await seedDefaultRules(r); // 二度目の seed で drift 検知 → UPDATE
    const after = await r.find("default-tick");
    expect(after?.instructions).not.toBe("OLD instructions");
    expect(after?.instructions).toMatch(/司会/);
    expect(after?.cooldown_sec).toBe(300);
    expect(after?.description).toMatch(/default 5-min tick/);
  });

  it("does not overwrite default-tick if a human/ai changed added_by", async () => {
    await seedDefaultRules(r);
    const db = (r as unknown as { db: DbPort }).db;
    await db.exec(`UPDATE rules SET added_by = 'human', instructions = ? WHERE id = ?`, ["HUMAN-EDITED", "default-tick"]);
    await seedDefaultRules(r);
    expect((await r.find("default-tick"))?.instructions).toBe("HUMAN-EDITED");
  });

  it("retires legacy default-5sec-tick when seeding", async () => {
    // 過去の状態を再現
    await r.insert({
      id: "default-5sec-tick",
      description: "legacy",
      trigger_type: "tick",
      tick_sec: 5,
      event_kind: null,
      conditions: "[]",
      instructions: "...",
      target: null,
      cooldown_sec: 5,
      added_by: "system",
    });
    await seedDefaultRules(r);
    const old = await r.find("default-5sec-tick");
    expect(old?.enabled).toBe(0);
    expect(old?.removed_reason).toMatch(/replaced by default-tick/);
    const fresh = await r.find("default-tick");
    expect(fresh?.tick_sec).toBe(300);
  });

  it("insert + find + toggle", async () => {
    await r.insert({
      id: "foo", description: "bar",
      trigger_type: "event", tick_sec: null, event_kind: "edit",
      conditions: "[]", instructions: "do something",
      target: "chitchat", cooldown_sec: 30, added_by: "human",
    });
    expect((await r.find("foo"))?.enabled).toBe(1);
    await r.toggle("foo", false);
    expect((await r.find("foo"))?.enabled).toBe(0);
  });

  it("setLastFired updates timestamp", async () => {
    await r.insert({
      id: "x", description: null, trigger_type: "tick", tick_sec: 5,
      event_kind: null, conditions: "[]", instructions: "...", target: null,
      cooldown_sec: 5, added_by: "system",
    });
    await r.setLastFired("x", 12345);
    expect((await r.find("x"))?.last_fired_at).toBe(12345);
  });

  it("remove sets removed_at + reason", async () => {
    await r.insert({
      id: "y", description: null, trigger_type: "tick", tick_sec: 5,
      event_kind: null, conditions: "[]", instructions: "...", target: null,
      cooldown_sec: 5, added_by: "ai",
    });
    expect(await r.remove("y", "ai", "no longer needed")).toBe(true);
    const after = await r.find("y");
    expect(after?.enabled).toBe(0);
    expect(after?.removed_reason).toBe("no longer needed");
    expect(after?.removed_by).toBe("ai");
  });

  it("log + recentLogs", async () => {
    await r.log({ rule_id: "x", action: "fire", actor: "ai", detail: "posted" });
    await r.log({ rule_id: "x", action: "skip", actor: "engine", detail: "cooldown" });
    const logs = await r.recentLogs(10);
    expect(logs).toHaveLength(2);
    const actions = logs.map((l) => l.action).sort();
    expect(actions).toEqual(["fire", "skip"]);
  });

  it("default-tick instructions are short (Haiku 追加指示用) and target chitchat", async () => {
    await seedDefaultRules(r);
    const rule = await r.find("default-tick");
    const inst = rule?.instructions ?? "";
    // 旧来の長文ガードは review.ts (決定的レビュー) に移管. ここは描画への短い追加指示のみ.
    expect(inst).toMatch(/司会/);
    expect(inst.length).toBeLessThan(200);
    expect(rule?.target).toBe("chitchat");
  });
});
