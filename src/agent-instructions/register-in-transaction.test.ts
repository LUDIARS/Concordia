import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { queryOne } from "../db/port/db-port.js";
import type { InstructionEvent } from "./instruction-events.js";
import { InstructionService } from "./instruction-service.js";

const input = { agent: "muse" as const, type: "playtest" as const, title: "t", body: "b", params: {} };

function setup() {
  const { db, port } = makeTestDbPort();
  db.exec("CREATE TABLE side_rows (key TEXT PRIMARY KEY)");
  const emitted: InstructionEvent[] = [];
  let seq = 0;
  const service = new InstructionService({
    store: new SqliteAgentInstructionStore(port),
    randomSuffix: () => (seq++).toString(16).padStart(6, "0"),
    events: (event) => { emitted.push(event); },
  });
  const sideRows = async () => (await port.query<{ key: string }>("SELECT key FROM side_rows ORDER BY key")).map((row) => row.key);
  return { port, service, emitted, sideRows };
}

describe("InstructionService.registerInTransaction", () => {
  it("commits the caller's rows with the instruction and emits the event only after commit", async () => {
    const { port, service, emitted, sideRows } = setup();
    const seenInside: number[] = [];
    const id = await service.registerInTransaction(async (tx, register) => {
      await tx.exec("INSERT INTO side_rows (key) VALUES (?)", ["before"]);
      const registered = await register(input);
      seenInside.push(emitted.length);
      await tx.exec("INSERT INTO side_rows (key) VALUES (?)", ["after"]);
      return registered.id;
    });
    expect(seenInside).toEqual([0]);
    expect(emitted).toEqual([expect.objectContaining({ kind: "registered", id })]);
    expect(await sideRows()).toEqual(["after", "before"]);
    expect(await queryOne(port, "SELECT id FROM agent_instructions WHERE id = ?", [id])).toEqual({ id });
  });

  it("rolls back the caller's rows and the instruction together and emits nothing when the work throws", async () => {
    const { port, service, emitted, sideRows } = setup();
    await expect(service.registerInTransaction(async (tx, register) => {
      await tx.exec("INSERT INTO side_rows (key) VALUES (?)", ["kept?"]);
      await register(input);
      throw new Error("later step failed");
    })).rejects.toThrow("later step failed");
    expect(emitted).toEqual([]);
    expect(await sideRows()).toEqual([]);
    expect(await queryOne<{ n: number }>(port, "SELECT COUNT(*) AS n FROM agent_instructions")).toEqual({ n: 0 });
  });
});
