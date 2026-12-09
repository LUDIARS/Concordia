/**
 * vitest 全体 setup (vitest.config.ts の test.setupFiles から読み込まれる).
 * 各テスト後に helpers が登録したリソース (in-memory DB / tmpdir / env 退避) を
 * 確実に解放する。
 *
 * あわせて **Claude CLI 呼び出しを止める**。 report 生成 (narrative / summary-flags) は
 * 実 `claude -p` を叩くため、 フルスイートの負荷で落ちて session 終了系のテストが
 * 低頻度で赤くなっていた。 落ちる場所が回ごとに変わるので、 無関係な変更が
 * 「自分が壊した」ように見える。
 *
 * 既存の運転スイッチ (`CONCORDIA_DISABLE_CLAUDE`) をそのまま使う。 立てると narrative は
 * fallback テンプレートに、 summary-flags は空になり、 **どちらも決定論的**になる。
 * テストが外部バイナリとネットワークに依存しなくなる。
 */

import { mkdtempSync, realpathSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach } from "vitest";
import { flushCleanups } from "./cleanup.js";
import { sessionGitHookTestEnvironmentPatch } from "../../src/control/session-git-hook-test-environment.js";
import { buildRoleMap } from "../../src/model-catalog/role-map.js";
import { writeRoleMapFile } from "../../src/model-catalog/role-map-file.js";

// Git fixtures inherit the Vitest worker environment.
for (const [name, value] of Object.entries(sessionGitHookTestEnvironmentPatch(process.env))) {
  if (value === undefined) delete process.env[name];
  else process.env[name] = value;
}

// TEMP / TMP が 8.3 短縮形 (C:\Users\MITARA~1.KAZ\...) の PC では、 tmpdir() 由来のパスと
// git / realpath が返す長い形が一致せず、 cwd を比べるテストが環境だけで赤くなる
// (2026-10-11 MELPOT)。 テスト中の一時ディレクトリは長い形に揃える。
for (const key of ["TEMP", "TMP"] as const) {
  const value = process.env[key];
  if (!value) continue;
  try {
    process.env[key] = realpathSync.native(value);
  } catch {
    // 実在しない TEMP はそのまま (tmpdir() の既定動作に任せる)。
  }
}

// isolate: false では process.env が test file 間で共有される。 setupFiles は各 file の
// collection 前に再実行されるので、 前の file が値を変更・削除していても既定値へ戻す。
// 実 CLI を検証する個別テストは、この setup の実行後に明示的に上書きする。
process.env.CONCORDIA_DISABLE_CLAUDE = "1";
// 委託指示書の「ドメイン先行」前置き (delegation/domain-preamble.ts) は warm Anatomia
// server を叩く。 テストを外部サービスの生死に依存させないため既定で切る
// (織り込みそのものは domain-preamble.test.ts が deps 差し替えで検証する)。
process.env.CONCORDIA_DELEGATION_DOMAIN_PREAMBLE = "0";
// Lapilli one-shot は役割名を role map ファイルから解決する (spec/feature/model-role-map.md)。
// 実機のファイル (%LOCALAPPDATA%\LUDIARS\model-roles.json) に依存させず、 Cc の初期値で作った表を読ませる。
// `@vitest-environment jsdom` の file (web/src の画面テスト) では、この setup の中の node:os / node:fs が
// ブラウザ向けの空の代用品になり tmpdir() が関数でない。role map を読むのは node 側のコードだけなので、
// DOM のある環境では作らない (作ろうとすると web の画面テストが setup で全部落ちる)。
const nodeFileSystem = typeof tmpdir === "function" && typeof mkdtempSync === "function";
if (!process.env.CONCORDIA_TEST_ROLE_MAP_FILE && nodeFileSystem) {
  const file = join(mkdtempSync(join(tmpdir(), "cc-test-role-map-")), "model-roles.json");
  await writeRoleMapFile(file, buildRoleMap({ roles: [], catalog: [], nowMs: 0 }));
  process.env.CONCORDIA_TEST_ROLE_MAP_FILE = file;
}
if (process.env.CONCORDIA_TEST_ROLE_MAP_FILE) process.env.LUDIARS_MODEL_ROLES_FILE = process.env.CONCORDIA_TEST_ROLE_MAP_FILE;

afterEach(async () => {
  await flushCleanups();
});
