import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../../tests/helpers/db.js";
import { ManagementRepository } from "../../management/repository.js";
import { MergeReturnRepository } from "../../conflux/merge-return-repository.js";
import { StoredGen5SignalSource } from "./signal-source.js";

const REGISTERED = [{ code: "ICE", project: "ICE" }, { code: "Ai", project: "Amicii" }];

function setup() {
  const db = testDbPort(makeTestDb());
  const events = new ManagementRepository(db);
  const returns = new MergeReturnRepository(db);
  let n = 0;
  const event = (project: string, source: string, kind: string, at: number) => events.insertEvent({
    event_key: `${source}:${kind}:${(n += 1)}`, source, kind, project_code: project, target_key: null, origin: "ai",
    parent_request_id: null, summary: `${source}:${kind} #${n}`, ref_url: null, observed_at: at, created_at: at + 5,
  });
  const ret = (project: string, status: "queued" | "disabled", at: number) => returns.insert({
    project_code: project, merge_commit_sha: `sha${at}`, branch: "main", observation_key: `obs-${project}-${at}`,
    status, reason: null, build_key: null, instruction_id: null, observed_at: at,
  });
  return { source: new StoredGen5SignalSource(events, returns), event, ret };
}

describe("StoredGen5SignalSource (CC-GEN5-STATUS-01/03)", () => {
  it("出所と kind ごとに最後の 1 件を返し、 別の綴りで保存された行もこのプロジェクトに寄せる", async () => {
    const { source, event } = setup();
    await event("ice", "ig", "playtest-review", 100);
    await event("ICE", "ig", "playtest-review", 200);
    await event("ICE", "cf", "build", 150);
    await event("Ai", "cf", "build", 999);
    const signals = await source.signals("ICE", REGISTERED);
    expect(signals).toEqual([
      { seq: 2, source: "ig", kind: "playtest-review", summary: "ig:playtest-review #2", observed_at: 200, received_at: 205 },
      { seq: 3, source: "cf", kind: "build", summary: "cf:build #3", observed_at: 150, received_at: 155 },
    ]);
  });

  it("受付台帳の最後の記録と最後の queued をシグナルにする (他のプロジェクトは読まない)", async () => {
    const { source, ret } = setup();
    await ret("ICE", "queued", 100);
    await ret("ICE", "disabled", 200);
    await ret("Ai", "queued", 300);
    const signals = await source.signals("ICE", REGISTERED);
    expect(signals).toEqual([
      expect.objectContaining({ seq: null, source: "merge-return", kind: "observed", observed_at: 200 }),
      expect.objectContaining({ seq: null, source: "merge-return", kind: "queued", observed_at: 100 }),
    ]);
  });

  it("何も無ければ空", async () => {
    expect(await setup().source.signals("ICE", REGISTERED)).toEqual([]);
  });
});
