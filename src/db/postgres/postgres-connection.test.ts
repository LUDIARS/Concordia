import { describe, expect, it } from "vitest";

import { acquirePostgresPool, parseBool, parseInt8, parseNumeric, parseTimestamptz } from "./postgres-connection.js";

describe("Postgres value parsing", () => {
  it("reads bigint and numeric as numbers and refuses values that would lose precision", () => {
    expect(parseInt8("1733800000000")).toBe(1_733_800_000_000);
    expect(parseInt8("-5")).toBe(-5);
    expect(() => parseInt8("9223372036854775807")).toThrow(RangeError);
    expect(parseNumeric("12.5")).toBe(12.5);
    expect(() => parseNumeric("NaN")).toThrow(RangeError);
  });

  it("reads booleans as 1 and 0 like SQLite comparisons", () => {
    expect(parseBool("t")).toBe(1);
    expect(parseBool("f")).toBe(0);
  });

  it("reads timestamptz in the toISOString form", () => {
    expect(parseTimestamptz("2026-12-10 01:02:03.456+00")).toBe("2026-12-10T01:02:03.456Z");
    expect(parseTimestamptz("2026-12-10 10:02:03+09")).toBe("2026-12-10T01:02:03.000Z");
    expect(() => parseTimestamptz("not a time")).toThrow(RangeError);
  });

  it("refuses schema names that cannot be placed in search_path", async () => {
    await expect(acquirePostgresPool({ url: "postgres://db.invalid/x", schema: "bad name" })).rejects.toThrow(/schema name/);
  });
});
