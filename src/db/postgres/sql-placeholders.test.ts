import { describe, expect, it } from "vitest";

import { toPostgresPlaceholders } from "./sql-placeholders.js";

describe("Postgres placeholders", () => {
  it("numbers positional parameters in order", () => {
    expect(toPostgresPlaceholders("SELECT * FROM t WHERE a = ? AND b IN (?, ?) LIMIT ?"))
      .toBe("SELECT * FROM t WHERE a = $1 AND b IN ($2, $3) LIMIT $4");
  });

  it("leaves question marks inside literals, quoted identifiers, comments and dollar quotes", () => {
    const sql = [
      "SELECT '?', 'it''s ?', \"col?\" -- why?",
      "/* any? */ FROM t WHERE x = ? AND y = $tag$ ? $tag$ AND z = $$?$$ AND w = ?",
    ].join("\n");
    expect(toPostgresPlaceholders(sql)).toBe([
      "SELECT '?', 'it''s ?', \"col?\" -- why?",
      "/* any? */ FROM t WHERE x = $1 AND y = $tag$ ? $tag$ AND z = $$?$$ AND w = $2",
    ].join("\n"));
  });

  it("rewrites empty value lists the way SQLite reads them", () => {
    expect(toPostgresPlaceholders("SELECT 1 FROM t WHERE id IN () AND a = ?")).toBe("SELECT 1 FROM t WHERE id = ANY('{}') AND a = $1");
    expect(toPostgresPlaceholders("DELETE FROM t WHERE id NOT IN ( )")).toBe("DELETE FROM t WHERE id <> ALL('{}')");
    expect(toPostgresPlaceholders("SELECT count() FROM t JOIN () x")).toBe("SELECT count() FROM t JOIN () x");
    expect(toPostgresPlaceholders("SELECT 'a IN ()' FROM t")).toBe("SELECT 'a IN ()' FROM t");
  });

  it("returns the same text for the same SQL", () => {
    const sql = "UPDATE t SET a = ? WHERE b = ?";
    expect(toPostgresPlaceholders(sql)).toBe(toPostgresPlaceholders(sql));
  });
});
