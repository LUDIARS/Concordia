import { inspect } from "node:util";

import { afterEach, describe, expect, it } from "vitest";

import { DB_BACKEND_ENV, DB_READONLY_URL_ENV, DB_URL_ENV, PostgresTarget, resolveDbTarget } from "./db-target.js";

const SAMPLE_URL = "postgres://concordia:hidden-part@db.invalid:5432/concordia";

describe("database target", () => {
  const saved = { backend: process.env[DB_BACKEND_ENV], url: process.env[DB_URL_ENV] };
  afterEach(() => {
    for (const [name, value] of [[DB_BACKEND_ENV, saved.backend], [DB_URL_ENV, saved.url]] as const) {
      if (value === undefined) delete process.env[name];
      else process.env[name] = value;
    }
  });

  it("stays on SQLite unless Postgres is selected", () => {
    expect(resolveDbTarget({}).kind).toBe("sqlite");
    expect(resolveDbTarget({ [DB_BACKEND_ENV]: "sqlite", [DB_URL_ENV]: SAMPLE_URL }).kind).toBe("sqlite");
    expect(resolveDbTarget({ [DB_BACKEND_ENV]: " SQLite " }).kind).toBe("sqlite");
  });

  it("refuses Postgres without a URL and unknown backends", () => {
    expect(() => resolveDbTarget({ [DB_BACKEND_ENV]: "postgres" })).toThrow(/needs CONCORDIA_DATABASE_URL/);
    expect(() => resolveDbTarget({ [DB_BACKEND_ENV]: "postgres", [DB_URL_ENV]: "  " })).toThrow(/needs CONCORDIA_DATABASE_URL/);
    expect(() => resolveDbTarget({ [DB_BACKEND_ENV]: "mysql" })).toThrow(/must be 'sqlite' or 'postgres'/);
  });

  it("hands the URL to the driver only", () => {
    const target = resolveDbTarget({ [DB_BACKEND_ENV]: "postgres", [DB_URL_ENV]: SAMPLE_URL });
    expect(target).toBeInstanceOf(PostgresTarget);
    expect((target as PostgresTarget).connectionUrl()).toBe(SAMPLE_URL);
    const shown = [JSON.stringify(target), String(target), inspect(target), Object.keys(target).join(","), JSON.stringify({ ...target })];
    for (const text of shown) expect(text).not.toContain("hidden-part");
  });

  it("takes the URL out of process.env so child processes do not inherit it", () => {
    process.env[DB_BACKEND_ENV] = "postgres";
    process.env[DB_URL_ENV] = SAMPLE_URL;
    const first = resolveDbTarget();
    expect(process.env[DB_URL_ENV]).toBeUndefined();
    expect((first as PostgresTarget).connectionUrl()).toBe(SAMPLE_URL);
    // 2 回目は預かった値を使う。
    expect((resolveDbTarget() as PostgresTarget).connectionUrl()).toBe(SAMPLE_URL);
  });

  it("also removes a URL left in process.env while running on SQLite", () => {
    process.env[DB_URL_ENV] = SAMPLE_URL;
    delete process.env[DB_BACKEND_ENV];
    expect(resolveDbTarget().kind).toBe("sqlite");
    expect(process.env[DB_URL_ENV]).toBeUndefined();
  });
});

describe("read-only database credential (db-port §17.2)", () => {
  const READ_URL = "postgres://concordia_read:hidden-read@db.invalid:5432/concordia";

  it("opens the read-only path with the read-only role when it is given", () => {
    const target = resolveDbTarget({ [DB_BACKEND_ENV]: "postgres", [DB_URL_ENV]: SAMPLE_URL, [DB_READONLY_URL_ENV]: READ_URL }) as PostgresTarget;
    expect(target.writable).toBe(true);
    expect(target.connectionUrl({ readOnly: true })).toBe(READ_URL);
    expect(target.connectionUrl()).toBe(SAMPLE_URL);
  });

  it("a process with only the read-only role can read but cannot open for writing", () => {
    const target = resolveDbTarget({ [DB_BACKEND_ENV]: "postgres", [DB_READONLY_URL_ENV]: READ_URL }) as PostgresTarget;
    expect(target.writable).toBe(false);
    expect(target.connectionUrl({ readOnly: true })).toBe(READ_URL);
    expect(() => target.connectionUrl()).toThrow(/read-only Postgres credential/);
    const shown = [JSON.stringify(target), String(target), inspect(target)];
    for (const text of shown) expect(text).not.toContain("hidden-read");
  });

  it("a writing process without a read-only role reads with its own URL", () => {
    const target = resolveDbTarget({ [DB_BACKEND_ENV]: "postgres", [DB_URL_ENV]: SAMPLE_URL }) as PostgresTarget;
    expect(target.connectionUrl({ readOnly: true })).toBe(SAMPLE_URL);
  });
});
