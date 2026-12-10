/**
 * 本体の DB の Postgres の台帳 (spec/design/db-port.md §15.3・§15.7)。 SQLite の台帳 (src/db/schema.ts、 版 1〜181) とは
 * 別に、 版 1 の baseline から数える。 baseline は SQLite の版 181 と同じ形の表を作る (baselines/concordia.ts)。
 *
 * SQLite の台帳に版を足したら、 ここにも同じ変更の版を足す (baseline は書き直さない)。
 *
 * SRP: Postgres の台帳の並びと、 期待する指紋だけ。
 */

import type { PortMigration } from "../port-migrator.js";
import { sqlMigration } from "../side-store/sql-migration.js";
import { CONCORDIA_POSTGRES_BASELINE } from "./baselines/concordia.js";

/** 本体の DB の Postgres の migration (版の順)。 */
export const CONCORDIA_POSTGRES_MIGRATIONS: readonly PortMigration[] = Object.freeze([
  sqlMigration({ version: 1, name: "concordia-baseline", statements: CONCORDIA_POSTGRES_BASELINE }),
]);

/**
 * 最新の版を当てたスキーマの指紋。 実機の Postgres で測るまでは null (台帳に残した指紋とだけ比べる)。
 * 測ったら、 Postgres で回すテスト (baselines.pg.test.ts、 spec/design/db-port.md §15.8) が出す値を置く。
 */
export const CONCORDIA_POSTGRES_FINGERPRINT: string | null = null;
