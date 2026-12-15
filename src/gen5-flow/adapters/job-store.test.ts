import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { Gen5JobRunner } from "../application/job-runner.js";
import type { Gen5EnabledProject } from "../application/driver-ports.js";
import { SqlGen5JobStore } from "./job-store.js";

const PROJECT: Gen5EnabledProject = {
  code: "ICE", name: "ICE", repoPath: null,
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: null, replay: null },
};

describe("SqlGen5JobStore (CC-GEN5-DRIVE-03)", () => {
  it("同じキーは 1 度だけ積み、 取り出しは 1 か所だけが取れる", async () => {
    const store = new SqlGen5JobStore(testDbPort(makeTestDb()));
    expect(await store.enqueue({ key: "proposal:a", kind: "proposal", project_code: "ICE", origin_key: "e1" }, 10)).toBe(true);
    expect(await store.enqueue({ key: "proposal:a", kind: "proposal", project_code: "ICE", origin_key: "e1" }, 11)).toBe(false);
    expect(await store.due(["proposal"], 9, 10)).toEqual([]);
    expect((await store.due(["proposal"], 10, 10)).map((job) => job.key)).toEqual(["proposal:a"]);
    expect(await store.due(["replay"], 10, 10)).toEqual([]);
    expect(await store.claim("proposal:a", 12)).toBe(true);
    expect(await store.claim("proposal:a", 12)).toBe(false);
  });

  it("再起動: running で残ったジョブは pending に戻し attempts を足す", async () => {
    const store = new SqlGen5JobStore(testDbPort(makeTestDb()));
    await store.enqueue({ key: "replay:a", kind: "replay", project_code: "ICE", origin_key: "x", payload: "{}" }, 1);
    await store.claim("replay:a", 2);
    expect(await store.recoverRunning(3)).toBe(1);
    expect(await store.find("replay:a")).toMatchObject({ state: "pending", attempts: 1, payload: "{}" });
  });
});

describe("Gen5JobRunner", () => {
  it("結果どおりに表を進める (retry は回数と次の時刻、 done は payload を残す)", async () => {
    const store = new SqlGen5JobStore(testDbPort(makeTestDb()));
    let now = 100;
    const outcomes = [
      { kind: "retry" as const, reason: "busy", delayMs: 50, countAttempt: true, payload: '{"p":1}' },
      { kind: "done" as const },
    ];
    const handler = vi.fn(async () => outcomes.shift()!);
    const runner = new Gen5JobRunner({
      store, now: () => now, warn: vi.fn(),
      projects: { byCode: (code) => (code === "ICE" ? PROJECT : null), byRepository: () => null },
      handlers: { proposal: handler, adoption: handler, replay: handler, implement: handler },
    });
    await store.enqueue({ key: "proposal:a", kind: "proposal", project_code: "ICE", origin_key: "e" }, now);
    await runner.runOne((await store.find("proposal:a"))!);
    expect(await store.find("proposal:a")).toMatchObject({ state: "pending", attempts: 1, next_attempt_at: 150, payload: '{"p":1}', last_error: "busy" });
    now = 150;
    await runner.runOne((await store.find("proposal:a"))!);
    expect(await store.find("proposal:a")).toMatchObject({ state: "done", payload: '{"p":1}', last_error: null });
  });

  it("Gen5 から外したプロジェクトのジョブは走らせずに失敗で閉じる", async () => {
    const store = new SqlGen5JobStore(testDbPort(makeTestDb()));
    const handler = vi.fn();
    const runner = new Gen5JobRunner({
      store, now: () => 1, warn: vi.fn(), projects: { byCode: () => null, byRepository: () => null },
      handlers: { proposal: handler, adoption: handler, replay: handler, implement: handler },
    });
    await store.enqueue({ key: "proposal:a", kind: "proposal", project_code: "ICE", origin_key: "e" }, 1);
    await runner.runOne((await store.find("proposal:a"))!);
    expect(handler).not.toHaveBeenCalled();
    expect(await store.find("proposal:a")).toMatchObject({ state: "failed" });
  });
});
