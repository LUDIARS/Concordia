import { describe, expect, it } from "vitest";
import { MemorySettingsStore } from "../admin/settings-store.js";
import { CONTROL_ENDED_LOG_KEY, CONTROL_ENDED_LOG_LIMIT, createEndedLog, parseEndedLog } from "./ended-log.js";

function store() {
  return new MemorySettingsStore();
}

describe("ended session log", () => {
  it("appends, lists and clears ended sessions under an internal key", async () => {
    const settings = store();
    const log = createEndedLog(settings);
    await log.append([]);
    expect(settings.get(CONTROL_ENDED_LOG_KEY)).toBeNull();
    await log.append([{ session_id: "a", project: "Cc", reason: "担当 PR がマージ済み", ended_at: 1 }]);
    await log.append([{ session_id: "b", project: "At", reason: "委託 run の終了を親が受け取り済み", ended_at: 2 }]);
    expect(log.list().map((r) => r.session_id)).toEqual(["a", "b"]);
    await log.clear();
    expect(log.list()).toEqual([]);
    expect(CONTROL_ENDED_LOG_KEY.startsWith("admin.") || CONTROL_ENDED_LOG_KEY.startsWith("harness.")).toBe(false);
  });

  it("keeps only the newest records up to the limit and ignores broken values", async () => {
    const settings = store();
    const log = createEndedLog(settings);
    await log.append(Array.from({ length: CONTROL_ENDED_LOG_LIMIT + 5 }, (_, i) => ({ session_id: `s${i}`, project: "Cc", reason: "r", ended_at: i })));
    expect(log.list()).toHaveLength(CONTROL_ENDED_LOG_LIMIT);
    expect(log.list()[0].session_id).toBe("s5");
    expect(parseEndedLog("{")).toEqual([]);
    expect(parseEndedLog(JSON.stringify([{ session_id: 1 }]))).toEqual([]);
  });
});
