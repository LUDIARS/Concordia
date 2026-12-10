import { expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { controlSessionRouter } from "../api/control-session.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { InstructionService } from "../agent-instructions/instruction-service.js";
import { ConfluxRepository } from "../conflux/repository.js";
import { PlaytestDeliveryEvidence } from "../playtest-review/delivery-evidence.js";
import { readExternalBridges, renderExternalBridgeLines } from "./external-bridge-status.js";
import { renderHourlySummary } from "./hourly-summary.js";

it("reports all bridge states, queue counts and failure evidence in JSON and Markdown", async () => {
  const db = makeTestDb();
  const store = new SqliteAgentInstructionStore(testDbPort(db));
  let elapsed = 0;
  let configured = false;
  const now = () => new Date(Date.UTC(2026, 10, 21) + 1000 * elapsed);
  const muse = new InstructionService({ store, now });
  const review = new PlaytestDeliveryEvidence(testDbPort(db), now);
  const conflux = new ConfluxRepository(testDbPort(db));
  const externalBridges = async () => readExternalBridges({
    muse: async () => ({ configured, ...await store.evidence("muse") }),
    conflux: async () => ({ configured, ...await conflux.hookEvidence() }),
    playtest_review: async () => ({ configured, ...await review.read() }),
  }, () => {});
  const router = controlSessionRouter({
    isEnabled: () => true, holder: () => null, currentControlSessionId: () => null, boardRows: async () => [],
    dispatch: async () => { throw new Error("no dispatch in this scenario"); },
    externalBridges,
  });
  const statuses = async () => (await externalBridges()).map(({ status }) => status);
  expect(await statuses()).toEqual(["unconfigured", "unconfigured", "unconfigured"]);
  configured = true;
  expect(await statuses()).toEqual(["unused", "unused", "unused"]);
  const instruction = async () => muse.register({ agent: "muse", type: "playtest", title: "Test", body: "Play", params: {} });
  const success = await instruction();
  await muse.recordResult(success.id, { agent: "muse", status: "done", summary: "done" });
  const pending = await instruction();
  await muse.ack(pending.id, "muse");
  await instruction();
  await conflux.enqueue({ key: "build", path: "/api/hooks/build-events", payload: {} });
  await conflux.finishHook("build", +now());
  const target = { kind: "cc-channel" as const, target: "hq" };
  const outcome = { duplicate: false, unconfigured: false, delivered: [{ target }], failed: [], tabula: null, video: null };
  await review.record(outcome);
  expect(await statuses()).toEqual(["healthy", "healthy", "healthy"]);
  elapsed++;
  await muse.recordResult((await instruction()).id, { agent: "muse", status: "failed", summary: "trial failed" });
  await conflux.enqueue({ key: "merge", path: "/api/hooks/integration", payload: {} });
  await conflux.finishHook("merge", +now(), 1000, "HTTP 503");
  await review.record({ ...outcome, delivered: [], failed: [{ target, error: "private response" }] });
  const json = await (await router.request("/board")).json();
  expect(json.external_bridges).toEqual([
    expect.objectContaining({ id: "muse", status: "failed", last_failure_reason: "trial failed", pending: 1, running: 1 }),
    expect.objectContaining({ id: "conflux", status: "failed", last_failure_reason: "HTTP 503" }),
    expect.objectContaining({ id: "playtest_review", status: "failed", last_failure_reason: "チャット配送失敗" }),
  ]);
  const summary = renderHourlySummary([], +now(), [], undefined, renderExternalBridgeLines(await externalBridges()));
  expect(summary).toContain("Muse 指令ブリッジ / 失敗あり");
  expect(summary).toContain("Conflux 外部通知フック / 失敗あり");
  expect(summary).toContain("Playtest Review 受け口 / 失敗あり");
  expect(summary).toContain("保留 1 / 実行中 1");
  expect(summary).not.toContain("private response");
});
