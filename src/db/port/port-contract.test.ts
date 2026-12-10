import Database from "better-sqlite3";
import { afterAll, beforeAll, describe } from "vitest";
import { createSqliteDbPort } from "./sqlite-driver.js";
import type { DbPort } from "./types.js";
import { definePortContract } from "../../../tests/helpers/port-contract.js";

// 同じ確かめを Postgres でも回す (port-contract.pg.test.ts)。
describe("DbPort contract on SQLite", () => {
  let database: Database.Database;
  let port: DbPort;
  beforeAll(() => {
    database = new Database(":memory:");
    port = createSqliteDbPort(database);
  });
  afterAll(async () => {
    await port.close();
    if (database.open) database.close();
  });
  definePortContract(() => port);
});
