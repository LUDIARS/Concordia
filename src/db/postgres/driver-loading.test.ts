import { readdirSync, readFileSync, statSync } from "node:fs";
import { join, relative } from "node:path";

import { describe, expect, it } from "vitest";

const SRC = join(import.meta.dirname, "..", "..");

function sourceFiles(dir: string): string[] {
  return readdirSync(dir).flatMap((name) => {
    const path = join(dir, name);
    if (statSync(path).isDirectory()) return sourceFiles(path);
    return /\.ts$/.test(name) && !/\.test\.ts$/.test(name) ? [path] : [];
  });
}

const files = sourceFiles(SRC).map((path) => ({ path: relative(SRC, path).split("\\").join("/"), text: readFileSync(path, "utf8") }));

/** 値として postgres.js を読み込む書き方 (型だけの import は除く)。 */
const VALUE_IMPORT = /(?:^|\n)\s*import\s+(?!type\b)[^;]*?from\s+["']postgres["']|import\(\s*["']postgres["']\s*\)|require\(\s*["']postgres["']\s*\)/;

describe("Postgres driver loading", () => {
  it("loads postgres.js from the connection module only", () => {
    const loaders = files.filter((file) => VALUE_IMPORT.test(file.text)).map((file) => file.path);
    expect(loaders).toEqual(["db/postgres/postgres-connection.ts"]);
  });

  it("loads the connection module only through a dynamic import", () => {
    const value = /(?:^|\n)\s*import\s+(?!type\b)[^;]*?from\s+["'][^"']*postgres\/(postgres-connection|open-postgres)\.js["']/;
    const staticImporters = files
      .filter((file) => !file.path.startsWith("db/postgres/"))
      .filter((file) => value.test(file.text))
      .map((file) => file.path);
    expect(staticImporters).toEqual([]);
  });
});
