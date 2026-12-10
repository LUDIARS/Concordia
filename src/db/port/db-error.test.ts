import { inspect } from "node:util";

import { describe, expect, it } from "vitest";

import { ConcordiaDbError, redactDbError } from "./db-error.js";

/** postgres.js が投げるエラーの形 (値を引用する項目を持つ)。 */
function driverError(): Error {
  return Object.assign(new Error("duplicate key value violates unique constraint \"teams_pkey\""), {
    code: "23505",
    severity: "ERROR",
    detail: "Key (id)=(person-value-1) already exists.",
    hint: "value hint person-value-2",
    where: "SQL statement near person-value-3",
    table_name: "teams",
    constraint_name: "teams_pkey",
    query: "INSERT INTO teams (id) VALUES ($1)",
    parameters: ["person-value-4"],
  });
}

describe("database error redaction", () => {
  it("keeps only the error code, table and constraint", () => {
    const redacted = redactDbError(driverError());
    expect(redacted).toBeInstanceOf(ConcordiaDbError);
    expect(redacted).toMatchObject({ backend: "postgres", code: "23505", table: "teams", constraint: "teams_pkey" });
    expect(redacted.message).toBe("Concordia postgres database error (code 23505, table teams, constraint teams_pkey).");
    expect(redacted.cause).toBeUndefined();
  });

  it("does not carry values, SQL or bound parameters anywhere", () => {
    const redacted = redactDbError(driverError());
    const shown = [redacted.message, redacted.stack ?? "", JSON.stringify(redacted), inspect(redacted, { depth: 5 })].join("\n");
    expect(shown).not.toMatch(/person-value/);
    expect(shown).not.toMatch(/INSERT INTO/);
  });

  it("drops fields that are not plain codes or identifiers", () => {
    const redacted = redactDbError({ code: "bad code with value", table_name: "Teams\"; x", constraint_name: 42 });
    expect(redacted).toMatchObject({ code: null, table: null, constraint: null });
    expect(redactDbError("not an object")).toMatchObject({ code: null });
  });

  it("returns an already redacted error unchanged", () => {
    const once = redactDbError(driverError());
    expect(redactDbError(once)).toBe(once);
  });
});
