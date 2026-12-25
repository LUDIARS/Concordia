import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, describe, expect, it } from "vitest";
import { execFileSeparateAccountOneShot, spawnSeparateAccountOneShot } from "./separate-account-spawn.js";

// 本物の claude / codex は起動しない。 node で env を書き出すだけの台本を起動し、 子に届いた env を見る。
// キーはテスト用の仮の値で、 実在のキーではない。

const dir = mkdtempSync(join(tmpdir(), "cc-separate-account-"));
const script = join(dir, "print-env.mjs");
writeFileSync(script, [
  "const pick = ['ANTHROPIC_API_KEY', 'CODEX_API_KEY', 'CODEX_HOME', 'CLAUDE_CODE_OAUTH_TOKEN'];",
  "process.stdout.write(JSON.stringify(Object.fromEntries(pick.map((k) => [k, process.env[k] ?? null]))));",
].join("\n"));
afterAll(() => rmSync(dir, { recursive: true, force: true }));

describe("separate account spawn adapter", () => {
  it("keeps the built ANTHROPIC_API_KEY that the shared subscription launcher would strip", async () => {
    const child = spawnSeparateAccountOneShot(process.execPath, [script, "-p", "--model", "claude-test"], { env: { PATH: process.env.PATH, ANTHROPIC_API_KEY: "test-anthropic-key", CLAUDE_CONFIG_DIR: dir } });
    let out = "";
    child.stdout.setEncoding("utf8").on("data", (chunk: string) => { out += chunk; });
    child.stdin.end();
    await new Promise((resolve) => child.on("close", resolve));
    expect(JSON.parse(out)).toEqual({ ANTHROPIC_API_KEY: "test-anthropic-key", CODEX_API_KEY: null, CODEX_HOME: null, CLAUDE_CODE_OAUTH_TOKEN: null });
  });

  it("keeps CODEX_API_KEY and CODEX_HOME for codex exec", async () => {
    const out = await new Promise<string>((resolve, reject) => {
      execFileSeparateAccountOneShot(process.execPath, [script, "exec"], {
        // モデル指定が無いので役割名 (sol) を role map から解決する。 実機の表 (%LOCALAPPDATA% など) に依存させず、
        // テストの setup が作った表 (tests/helpers/setup.ts) を子の env にも渡す。
        env: { PATH: process.env.PATH, CODEX_API_KEY: "test-openai-key", CODEX_HOME: dir, LUDIARS_MODEL_ROLES_FILE: process.env.LUDIARS_MODEL_ROLES_FILE }, encoding: "utf8",
      }, (error, stdout) => (error ? reject(error) : resolve(stdout)));
    });
    expect(JSON.parse(out)).toMatchObject({ CODEX_API_KEY: "test-openai-key", CODEX_HOME: dir, ANTHROPIC_API_KEY: null });
  });

  it("refuses to launch without a built key environment", () => {
    expect(() => spawnSeparateAccountOneShot(process.execPath, [script, "-p"], { env: { PATH: process.env.PATH } })).toThrow();
  });
});
