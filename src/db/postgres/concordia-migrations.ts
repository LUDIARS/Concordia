/**
 * 本体の DB の Postgres の台帳 (spec/design/db-port.md §15.3)。 SQLite の台帳 (src/db/schema.ts、 版 1〜181) とは
 * 別に、 版 1 の baseline から数える。 baseline は SQLite の最新の版と同じ形の表を作る。
 *
 * SRP: Postgres の台帳の並びと、 期待する指紋だけ。
 */

import type { PortMigration } from "../port-migrator.js";

/** 本体の DB の Postgres の migration (版の順)。 */
export const CONCORDIA_POSTGRES_MIGRATIONS: readonly PortMigration[] = Object.freeze([]);

/**
 * 最新の版を当てたスキーマの指紋。 実機の Postgres で測るまでは null (台帳に残した指紋とだけ比べる)。
 * 測ったら、 契約テスト (src/db/postgres/*.contract.test.ts) が出す値を置く。
 */
export const CONCORDIA_POSTGRES_FINGERPRINT: string | null = null;
