/**
 * W5-4: 未露出の設定を検出する回帰テスト。
 *
 * ソースに現れる env 名 / DB 設定キーがレジストリに登録されていなければ落ちる。
 * 「また WebUI に出ていない設定が増える」 を構造的に止めるのがこのテストの役目なので、
 * 落ちたときの正しい対処は **除外リストに足すことではなく定義を書くこと**。
 */

import { fileURLToPath } from "node:url";
import { dirname, resolve } from "node:path";
import { describe, expect, it } from "vitest";
import { registeredDbKeys, registeredEnvNames } from "./definitions/index.js";
import {
  DB_KEY_COVERAGE_EXCLUSIONS,
  ENV_COVERAGE_EXCLUSIONS,
  scanSourceSettingKeys,
} from "./coverage-scan.js";

const SRC_ROOT = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..");

describe("設定レジストリのカバレッジ", () => {
  const scanned = scanSourceSettingKeys(SRC_ROOT);

  it("exposes the Slack knowledge channel setting and keeps the Java executable environment outside settings", () => {
    expect(registeredEnvNames().has("CC_KNOWLEDGE_SLACK_SCOPES")).toBe(true);
    expect(scanned.envNames.has("JAVA_HOME")).toBe(true);
    expect(ENV_COVERAGE_EXCLUSIONS.JAVA_HOME).toContain("子プロセス");
    expect(registeredEnvNames().has("JAVA_HOME")).toBe(false);
  });

  it("registers the stall watchdog's switch, threshold and output path", () => {
    const registered = registeredEnvNames();
    for (const name of ["CONCORDIA_STALL_STACK", "CONCORDIA_STALL_STACK_MS", "CONCORDIA_STALL_STACK_FILE"]) {
      expect(registered.has(name)).toBe(true);
    }
  });

  it("TEAM_ID is only child launch context; real model settings are registered", () => {
    // CONCORDIA_TEAM_ID は子へ渡す env の object のキーとしてだけ書く (予算の再開で代入していた箇所は B10 で外した)。
    expect(scanned.envNames.has("CONCORDIA_TEAM_ID")).toBe(false);
    expect(registeredEnvNames().has("CONCORDIA_TEAM_ID")).toBe(false);
    for (const name of ["CONCORDIA_CODEX_MODEL_CATALOG_EXECUTABLE", "CONCORDIA_CONSULT_ASTRA_TEMPLATE", "CONCORDIA_CONSULT_OPUS_TEMPLATE"]) {
      expect(registeredEnvNames().has(name)).toBe(true);
      expect(name in ENV_COVERAGE_EXCLUSIONS).toBe(false);
    }
  });

  it("role map の書き出し先と root command 緩和は設定として登録し、XDG_STATE_HOME は OS 提供として除外する", () => {
    for (const name of ["LUDIARS_MODEL_ROLES_FILE", "CONCORDIA_HARNESS_ROOT_COMMAND_RELAX"]) {
      expect(scanned.envNames.has(name)).toBe(true);
      expect(registeredEnvNames().has(name)).toBe(true);
      expect(name in ENV_COVERAGE_EXCLUSIONS).toBe(false);
    }
    expect(scanned.envNames.has("XDG_STATE_HOME")).toBe(true);
    expect(ENV_COVERAGE_EXCLUSIONS.XDG_STATE_HOME).toContain("OS 提供");
    expect(registeredEnvNames().has("XDG_STATE_HOME")).toBe(false);
  });

  it("ソースが読む env は全てレジストリに登録されている", () => {
    const registered = registeredEnvNames();
    const missing = [...scanned.envNames]
      .filter((name) => !registered.has(name))
      .filter((name) => !(name in ENV_COVERAGE_EXCLUSIONS))
      .sort();

    expect(
      missing,
      `レジストリ未登録の env があります。 src/config/settings/definitions/ に定義を足してください` +
        ` (Concordia の設定でないものだけ ENV_COVERAGE_EXCLUSIONS に理由付きで追加): ${missing.join(", ")}`,
    ).toEqual([]);
  });

  it("migration preflight uses the Vestigium-owned evidence directory", () => {
    expect(scanned.envNames.has("VESTIGIUM_LOGS_DIR")).toBe(true);
    expect(ENV_COVERAGE_EXCLUSIONS.VESTIGIUM_LOGS_DIR).toContain("Vestigium が所有");
    expect(registeredEnvNames().has("VESTIGIUM_LOGS_DIR")).toBe(false);
  });

  it("ソースが使う DB 設定キーは全てレジストリに登録されている", () => {
    const registered = registeredDbKeys();
    const missing = [...scanned.dbKeys]
      .filter((key) => !registered.has(key))
      .filter((key) => !(key in DB_KEY_COVERAGE_EXCLUSIONS))
      .sort();

    expect(
      missing,
      `レジストリ未登録の DB 設定キーがあります: ${missing.join(", ")}`,
    ).toEqual([]);
  });

  it("走査が実際にキーを拾えている (空振りで緑になっていない)", () => {
    // 走査が壊れて 0 件になると上の 2 つが常に緑になる。 それを検出する番人。
    expect(scanned.envNames.size).toBeGreaterThan(50);
    expect(scanned.dbKeys.size).toBeGreaterThan(10);
  });

  it("除外リストは実在するキーだけを挙げている", () => {
    // 消えたキーの除外が残ると、 同名の設定を後から足したとき黙って見逃す。
    const staleEnv = Object.keys(ENV_COVERAGE_EXCLUSIONS)
      .filter((name) => !scanned.envNames.has(name))
      .sort();
    expect(staleEnv, `ソースに現れない env の除外が残っています: ${staleEnv.join(", ")}`).toEqual([]);
  });
});
