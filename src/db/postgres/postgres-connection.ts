/**
 * Postgres の接続の束 (postgres.js) を、 プロセスの中で「URL・スキーマ・読み取り専用か」ごとに 1 つだけ持つ
 * (spec/design/db-port.md §15.2)。
 *
 * 本体の DB と別の保管庫 (別スキーマ) は同じ URL で開くが、 search_path が違うので束を分ける。 同じ組の口は束を
 * 共有し、 最後の口が閉じたときに束を閉じる。
 *
 * driver (postgres.js) を読み込むのはこのファイルだけ (テストで確かめる)。 SQLite で動いている間は読み込まない
 * (env で Postgres を選んだときだけ読み込む)。
 *
 * 値の受け取り方は SQLite の口と揃える:
 *   - bigint (int8) と numeric は数で受け取る (件数・ms の時刻・合計)。 安全な整数を超える bigint は黙って丸めずに止める。
 *   - 真偽 (式の結果。 表に真偽の列は無い) は 1/0 で受け取る (SQLite の比較の結果と同じ)。
 *   - json・jsonb は文字のまま受け取る (呼ぶ側が JSON.parse する)。
 *   - timestamptz (GLab-UnityHub の時刻) は `toISOString` の 24 文字で受け取る (SQLite で持っていた形)。
 *
 * SRP: 接続の束の貸し借りと、 値の受け取り方だけ。 SQL の走らせ方は postgres-driver.ts。
 */

import type { Sql } from "postgres";

const MAX_CONNECTIONS = 10;
const IDLE_TIMEOUT_SECONDS = 30;
const CONNECT_TIMEOUT_SECONDS = 10;

const OID = Object.freeze({
  bool: 16,
  int8: 20,
  json: 114,
  timestamptz: 1184,
  numeric: 1700,
  jsonb: 3802,
});

/** Postgres の識別子 (スキーマ名) として埋め込んでよい形。 */
const SCHEMA_NAME = /^[a-z_][a-z0-9_]{0,62}$/;

type PostgresFactory = typeof import("postgres");

let driverModule: PostgresFactory | null = null;

async function loadPostgres(): Promise<PostgresFactory> {
  driverModule ??= (await import("postgres")).default;
  return driverModule;
}

/** bigint を数で受け取る。 安全な整数に収まらない値は止める。 */
export function parseInt8(text: string): number {
  const value = Number(text);
  if (!Number.isSafeInteger(value)) throw new RangeError("A bigint value from the database exceeds the safe integer range.");
  return value;
}

/** numeric (bigint の合計など) を数で受け取る。 */
export function parseNumeric(text: string): number {
  const value = Number(text);
  if (!Number.isFinite(value)) throw new RangeError("A numeric value from the database is not a finite number.");
  return value;
}

/** 真偽を SQLite と同じ 1/0 で受け取る。 */
export function parseBool(text: string): number {
  return text === "t" || text === "true" ? 1 : 0;
}

/** timestamptz を `toISOString` の形で受け取る。 */
export function parseTimestamptz(text: string): string {
  // Postgres の出力 (`2026-12-10 01:02:03.456+00`) を Date が読める形に直す。
  const iso = text.replace(" ", "T").replace(/([+-]\d\d)$/, "$1:00");
  const value = new Date(iso);
  if (Number.isNaN(value.getTime())) throw new RangeError("A timestamptz value from the database could not be read.");
  return value.toISOString();
}

export interface PostgresPoolKey {
  readonly url: string;
  /** search_path に置くスキーマ。 無ければ DB の既定。 */
  readonly schema?: string;
  readonly readOnly?: boolean;
}

function connectionOptions({ schema, readOnly }: PostgresPoolKey): Record<string, unknown> {
  return {
    max: MAX_CONNECTIONS,
    idle_timeout: IDLE_TIMEOUT_SECONDS,
    connect_timeout: CONNECT_TIMEOUT_SECONDS,
    // 名前付きの prepared statement を接続に残さない (migration でスキーマが変わるため)。
    prepare: false,
    // NOTICE は値を引用しうるので、 どこへも出さない。
    onnotice: () => undefined,
    types: {
      concordiaBool: { to: OID.bool, from: [OID.bool], serialize: (value: unknown) => (value ? "t" : "f"), parse: parseBool },
      concordiaInt8: { to: OID.int8, from: [OID.int8], serialize: (value: unknown) => String(value), parse: parseInt8 },
      concordiaNumeric: { to: OID.numeric, from: [OID.numeric], serialize: (value: unknown) => String(value), parse: parseNumeric },
      concordiaJson: { to: OID.jsonb, from: [OID.json, OID.jsonb], serialize: (value: unknown) => String(value), parse: (text: string) => text },
      concordiaTimestamptz: {
        to: OID.timestamptz, from: [OID.timestamptz], serialize: (value: unknown) => String(value), parse: parseTimestamptz,
      },
    },
    connection: {
      application_name: readOnly ? "concordia-read-only" : "concordia",
      // timestamptz を UTC で受け取る (parseTimestamptz)。
      TimeZone: "UTC",
      ...(schema ? { search_path: schema } : {}),
      ...(readOnly ? { default_transaction_read_only: "on" } : {}),
    },
  };
}

interface PoolEntry {
  readonly sql: Sql;
  users: number;
}

const pools = new Map<string, PoolEntry>();

function poolKey({ url, schema, readOnly }: PostgresPoolKey): string {
  return `${readOnly ? "ro" : "rw"}\n${schema ?? ""}\n${url}`;
}

export interface PostgresPoolLease {
  readonly sql: Sql;
  /** 口を閉じるときに 1 回呼ぶ。 最後の利用者なら束を閉じる。 */
  release(): Promise<void>;
}

/**
 * 接続の束を借りる。 接続そのものは最初の SQL まで張らない (postgres.js の動き)。
 */
export async function acquirePostgresPool(key: PostgresPoolKey): Promise<PostgresPoolLease> {
  if (key.schema !== undefined && !SCHEMA_NAME.test(key.schema)) throw new TypeError("invalid Postgres schema name");
  const id = poolKey(key);
  let entry = pools.get(id);
  if (!entry) {
    const postgres = await loadPostgres();
    // 読み込みを待つ間に別の口が作っていたら、 そちらを使う。
    entry = pools.get(id);
    if (!entry) {
      entry = { sql: postgres(key.url, connectionOptions(key) as Parameters<PostgresFactory>[1]), users: 0 };
      pools.set(id, entry);
    }
  }
  const held = entry;
  held.users += 1;
  let released = false;
  return {
    sql: held.sql,
    async release() {
      if (released) return;
      released = true;
      held.users -= 1;
      if (held.users > 0) return;
      if (pools.get(id) === held) pools.delete(id);
      await held.sql.end({ timeout: 5 });
    },
  };
}
