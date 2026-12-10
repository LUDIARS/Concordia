import { describe, expect, it } from "vitest";

import { makeRawTestDb } from "../../../tests/helpers/db.js";
import { queryOne } from "./db-port.js";
import { dialectOf } from "./dialect.js";
import { createSqliteDbPort } from "./sqlite-driver.js";
import type { DbPort } from "./types.js";

function portWithDocs(): DbPort {
  const db = makeRawTestDb();
  db.exec("CREATE TABLE docs (id INTEGER PRIMARY KEY, body TEXT, n INTEGER)");
  return createSqliteDbPort(db);
}

async function valueOf<T>(port: DbPort, sql: string, params: readonly (string | number | null)[] = []): Promise<T> {
  return (await queryOne<{ v: T }>(port, sql, params))!.v;
}

describe("SQL dialect on SQLite", () => {
  const d = dialectOf("sqlite");

  it("reads JSON values the same way as json_extract", async () => {
    const port = portWithDocs();
    await port.exec("INSERT INTO docs (id, body) VALUES (1, ?), (2, 'not json')", [JSON.stringify({ a: { b: "x" }, n: 3, f: false })]);
    expect(await valueOf(port, `SELECT ${d.jsonText("body", "$.a.b")} AS v FROM docs WHERE id = 1`)).toBe("x");
    expect(await valueOf(port, `SELECT ${d.jsonNumber("body", "$.n")} AS v FROM docs WHERE id = 1`)).toBe(3);
    expect(await valueOf(port, `SELECT ${d.jsonBoolean("body", "$.f")} AS v FROM docs WHERE id = 1`)).toBe(0);
    expect(await valueOf(port, `SELECT ${d.jsonIsString("body", "$.a.b")} AS v FROM docs WHERE id = 1`)).toBe(1);
    expect(await valueOf(port, `SELECT ${d.jsonHas("body", "$.missing")} AS v FROM docs WHERE id = 1`)).toBe(0);
    expect(await valueOf(port, `SELECT ${d.jsonValid("body")} AS v FROM docs WHERE id = 2`)).toBe(0);
    expect(await valueOf(port, `SELECT ${d.jsonTextAtParam("body", "?")} AS v FROM docs WHERE id = 1`, [d.jsonPathParam("$.a.b")]))
      .toBe("x");
  });

  it("writes and removes JSON values", async () => {
    const port = portWithDocs();
    await port.exec("INSERT INTO docs (id, body) VALUES (1, ?)", [JSON.stringify({ keep: 1, drop: 2, nested: { gone: 3 } })]);
    await port.exec(`UPDATE docs SET body = ${d.jsonSet("body", [
      { path: "$.name", value: "?", type: "text" },
      { path: "$.size", value: "LENGTH(body)", type: "expression" },
    ])} WHERE id = 1`, ["n"]);
    await port.exec(`UPDATE docs SET body = ${d.jsonRemove("body", ["$.drop"])} WHERE id = 1`);
    await port.exec(`UPDATE docs SET body = ${d.jsonRemoveParams("body", 1)} WHERE id = 1`, [d.jsonPathParam("$.nested.gone")]);
    const body = JSON.parse(await valueOf<string>(port, "SELECT body AS v FROM docs WHERE id = 1")) as Record<string, unknown>;
    expect(body).toMatchObject({ keep: 1, name: "n", nested: {} });
    expect(body).not.toHaveProperty("drop");
    expect(typeof body.size).toBe("number");
  });

  it("lists array elements and aggregates objects", async () => {
    const port = portWithDocs();
    await port.exec("INSERT INTO docs (id, body, n) VALUES (1, 'a', 10), (2, 'b', 20), (3, 'c', 30)");
    const texts = await port.query<{ id: number }>(`SELECT id FROM docs WHERE body IN (${d.jsonEachText()}) ORDER BY id`, ['["a","c"]']);
    expect(texts.map((row) => row.id)).toEqual([1, 3]);
    const numbers = await port.query<{ id: number }>(`SELECT id FROM docs WHERE n IN (${d.jsonEachInteger()}) ORDER BY id`, ["[20]"]);
    expect(numbers.map((row) => row.id)).toEqual([2]);
    const all = await valueOf<string>(port, `SELECT ${d.jsonGroupArrayObject([["id", "id"], ["body", "body"]])} AS v FROM docs WHERE id < 3`);
    expect(JSON.parse(all)).toEqual(expect.arrayContaining([{ id: 1, body: "a" }, { id: 2, body: "b" }]));
    const none = await valueOf<string>(port, `SELECT ${d.jsonGroupArrayObject([["id", "id"]])} AS v FROM docs WHERE id > 9`);
    expect(JSON.parse(none)).toEqual([]);
  });

  it("keeps the two-argument MAX semantics, including NULL", async () => {
    const port = portWithDocs();
    expect(await valueOf(port, `SELECT ${d.greater("?", "?")} AS v`, [3, 5])).toBe(5);
    expect(await valueOf(port, `SELECT ${d.greater("?", "?")} AS v`, [3, null])).toBeNull();
  });

  it("builds characters, positions and the current time", async () => {
    const port = portWithDocs();
    expect(await valueOf(port, `SELECT ${d.position("?", d.charOf(10))} AS v`, ["ab\ncd"])).toBe(3);
    const now = await valueOf<number>(port, `SELECT ${d.epochSeconds()} AS v`);
    expect(Math.abs(now - Date.now() / 1000)).toBeLessThan(60);
    expect(d.forUpdateSkipLocked()).toBe("");
  });
});

describe("SQL dialect for Postgres", () => {
  const d = dialectOf("postgres");

  it("guards every JSON read with IS JSON and converts paths", () => {
    expect(d.jsonText("body", "$.a.b")).toBe("((CASE WHEN (body) IS JSON THEN CAST((body) AS jsonb) END) #>> '{a,b}')");
    expect(d.jsonPathParam("$.a.b")).toBe("{a,b}");
    expect(d.jsonValid("body")).toBe("((body) IS JSON)");
    expect(d.jsonNumber("body", "$.n")).toContain("jsonb_typeof");
    expect(d.jsonBoolean("body", "$.f")).toContain("'boolean'");
  });

  it("writes JSON with typed values so NULL stays a JSON null", () => {
    const sql = d.jsonSet("body", [{ path: "$.a", value: "?", type: "text" }, { path: "$.n", value: "?", type: "bigint" }]);
    expect(sql).toContain("jsonb_set(jsonb_set(");
    expect(sql).toContain("COALESCE(to_jsonb(CAST(? AS text)), 'null'::jsonb)");
    expect(sql).toContain("COALESCE(to_jsonb(CAST(? AS bigint)), 'null'::jsonb)");
    // 引数は書いた順に 1 度ずつ。
    expect(sql.split("?").length - 1).toBe(2);
    expect(sql.indexOf("AS text)")).toBeLessThan(sql.indexOf("AS bigint)"));
  });

  it("writes each argument of greater once", () => {
    const sql = d.greater("revision", "?");
    expect(sql.split("?").length - 1).toBe(1);
    expect(sql).toContain("bool_or(g.v IS NULL)");
  });

  it("uses Postgres functions for arrays, removal, time and positions", () => {
    expect(d.jsonEachText()).toBe("SELECT j.value FROM jsonb_array_elements_text(CAST(? AS jsonb)) AS j(value)");
    expect(d.jsonEachInteger()).toContain("CAST(j.value AS bigint)");
    expect(d.jsonRemove("body", ["$.a", "$.b.c"])).toBe(
      "CAST(((CASE WHEN (body) IS JSON THEN CAST((body) AS jsonb) END) #- '{a}' #- '{b,c}') AS text)");
    expect(d.jsonRemoveParams("body", 2).split("CAST(? AS text[])").length - 1).toBe(2);
    expect(d.jsonGroupArrayObject([["id", "b.id"]])).toBe("CAST(COALESCE(jsonb_agg(jsonb_build_object('id', b.id)), '[]'::jsonb) AS text)");
    expect(d.epochSeconds()).toContain("clock_timestamp()");
    expect(d.position("a", "b")).toBe("strpos(a, b)");
    expect(d.charOf(13)).toBe("chr(13)");
    expect(d.forUpdateSkipLocked()).toBe(" FOR UPDATE SKIP LOCKED");
  });

  it("refuses paths, keys and codes that cannot be embedded safely", () => {
    for (const dialect of [d, dialectOf("sqlite")]) {
      expect(() => dialect.jsonText("body", "$.a'b")).toThrow(/unsupported JSON path/);
      expect(() => dialect.jsonText("body", "a.b")).toThrow(/unsupported JSON path/);
      expect(() => dialect.jsonGroupArrayObject([["x'y", "1"]])).toThrow(/unsupported JSON key/);
      expect(() => dialect.charOf(0)).toThrow(/unsupported character code/);
      expect(() => dialect.jsonSet("body", [])).toThrow();
    }
  });
});
