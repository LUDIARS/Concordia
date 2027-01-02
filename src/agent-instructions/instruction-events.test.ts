import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { createInstructionEventRelay, type InstructionEvent } from "./instruction-events.js";
import { InstructionService } from "./instruction-service.js";

const input = { agent: "muse" as const, type: "run_task" as const, title: "件名", body: "本文", params: {} };

function setup(listener?: (event: InstructionEvent) => void | Promise<void>) {
  const warnings: Array<Record<string, unknown>> = [];
  const relay = createInstructionEventRelay({ warn: (detail) => { warnings.push(detail); } });
  if (listener) relay.attach(listener);
  const clock = { now: new Date("2026-11-23T00:00:00Z") };
  let seq = 0;
  const service = new InstructionService({
    store: new SqliteAgentInstructionStore(testDbPort(makeTestDb())),
    now: () => clock.now,
    randomSuffix: () => (seq++).toString(16).padStart(6, "0"),
    events: (event) => relay.emit(event),
  });
  const advance = (ms: number) => { clock.now = new Date(clock.now.getTime() + ms); };
  return { service, relay, warnings, advance };
}

describe("指令の出来事 (CC-INST-INV-08)", () => {
  it("emits registered / acked / finished / requeued with the instruction's agent and title", async () => {
    const events: InstructionEvent[] = [];
    const { service, advance } = setup((event) => { events.push(event); });
    const first = await service.register(input);
    const second = await service.register({ ...input, agent: "dots", title: "dots の件" });
    await service.ack(first.id, "muse");
    await service.ack(first.id, "muse"); // 重複は出さない
    await service.recordResult(first.id, { agent: "muse", status: "done", summary: "済み", detail: { b: 2, a: 1 } });
    await service.ack(second.id, "dots");
    advance(31 * 60 * 1000);
    await service.sweep();
    expect(events).toEqual([
      { kind: "registered", id: first.id, agent: "muse", type: "run_task", title: "件名", body: "本文", createdAt: "2026-11-23T00:00:00Z" },
      { kind: "registered", id: second.id, agent: "dots", type: "run_task", title: "dots の件", body: "本文", createdAt: "2026-11-23T00:00:00Z" },
      { kind: "acked", id: first.id, agent: "muse", title: "件名", ackedAt: "2026-11-23T00:00:00Z" },
      { kind: "finished", id: first.id, agent: "muse", title: "件名", status: "done", summary: "済み", detail: "{\"a\":1,\"b\":2}", finishedAt: "2026-11-23T00:00:00Z" },
      { kind: "acked", id: second.id, agent: "dots", title: "dots の件", ackedAt: "2026-11-23T00:00:00Z" },
      { kind: "requeued", id: second.id, agent: "dots", title: "dots の件" },
    ]);
  });

  it("a throwing or rejecting listener never fails register / ack / result (best-effort, warn only)", async () => {
    const { service, relay, warnings } = setup(() => { throw new Error("discord down"); });
    const { id } = await service.register(input);
    expect(await service.get(id)).toMatchObject({ status: "pending" });
    // 失敗した registered はスプールへ戻り、attach し直すと再送される (CC-INST-INV-12)。
    relay.attach(() => Promise.reject(new Error("rate limited")));
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(await service.ack(id, "muse")).toMatchObject({ kind: "accepted" });
    expect(await service.recordResult(id, { agent: "muse", status: "failed", summary: "x" })).toMatchObject({ kind: "accepted" });
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(warnings.map((w) => [w.kind, w.error])).toEqual([
      ["registered", "discord down"], ["registered", "rate limited"],
      ["acked", "rate limited"], ["finished", "rate limited"],
    ]);
  });

  it("spools events while no listener is attached and flushes them in order on attach (CC-INST-INV-12)", async () => {
    const { service, relay, warnings } = setup();
    const { id } = await service.register(input);
    await service.ack(id, "muse");
    expect(relay.spooledCount()).toBe(2);
    const delivered: string[] = [];
    relay.attach((event) => { delivered.push(event.kind); });
    expect(delivered).toEqual(["registered", "acked"]);
    expect(relay.spooledCount()).toBe(0);
    expect(warnings).toEqual([]);
    const bare = new InstructionService({ store: new SqliteAgentInstructionStore(testDbPort(makeTestDb())), events: () => { throw new Error("boom"); } });
    expect((await bare.register(input)).status).toBe("pending");
  });
});

describe("InstructionService.history (一覧の口)", () => {
  it("lists newest first, filters by agent and status, and includes body and parsed result detail", async () => {
    const { service, advance } = setup();
    const first = await service.register({ ...input, params: { a: 1 } });
    advance(1000);
    const second = await service.register({ ...input, agent: "dots" });
    await service.recordResult(first.id, { agent: "muse", status: "done", summary: "済み", detail: { ok: true } });
    expect((await service.history({ limit: 50 })).map((row) => row.id)).toEqual([second.id, first.id]);
    expect((await service.history({ agent: "dots", limit: 50 })).map((row) => row.id)).toEqual([second.id]);
    expect(await service.history({ status: "done", limit: 50 })).toEqual([expect.objectContaining({
      id: first.id, agent: "muse", body: "本文", params: { a: 1, dedupe_key: first.dedupeKey }, resultSummary: "済み", resultDetail: { ok: true },
    })]);
    expect((await service.history({ limit: 1 })).map((row) => row.id)).toEqual([second.id]);
    // 一覧は poll の順序・意味を変えない。
    expect(await service.poll("muse", "pending", 10)).toEqual([]);
    expect((await service.poll("dots", "pending", 10)).map((row) => row.id)).toEqual([second.id]);
  });

  it("delivers to subscribers besides the attached channel and survives their failures (Cc v5 管制カード)", async () => {
    const attached: string[] = [];
    const subscribed: string[] = [];
    const { service, relay, warnings } = setup((event) => { attached.push(event.kind); });
    const unsubscribe = relay.subscribe((event) => { subscribed.push(event.kind); });
    relay.subscribe(() => { throw new Error("subscriber broke"); });
    const first = await service.register({ ...input, agent: "dots", type: "card_triage" });
    expect(attached).toEqual(["registered"]);
    expect(subscribed).toEqual(["registered"]);
    expect(warnings).toHaveLength(1);
    unsubscribe();
    await service.ack(first.id, "dots");
    expect(attached).toEqual(["registered", "acked"]);
    expect(subscribed).toEqual(["registered"]);
  });
});
