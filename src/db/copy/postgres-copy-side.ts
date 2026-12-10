/**
 * 写しの道具の Postgres の側 (spec/feature/db-copy.md)。
 *
 * - 値は口の driver が SQLite に揃えた形で返す (bigint は数、 bytea は Buffer、 timestamptz は `toISOString` の形)。
 *   型は Postgres が守るので、 事実は読んだ値から作る。
 * - 採番は IDENTITY の sequence。 写した後に `setval(…, 次の番号, false)` で合わせる (次の nextval がその番号)。
 *   setval はトランザクションを rollback しても戻らないので、 写さなかったとき (試し実行・失敗) は前の状態へ戻す。
 * - 表と列は口のスキーマ (`current_schema()`。 別の保管庫は search_path がそのスキーマ) の information_schema から読む。
 *
 * SRP: Postgres に固有の読み書きだけ。
 */

import type { DbQueryable, DbValue } from "../port/types.js";
import type { CopyTable } from "./copy-plan.js";
import {
  countRows,
  deleteRows,
  insertInBatches,
  nullPrimaryKeys,
  pageClause,
  quoteIdent,
  selfReferenceIssues,
  type CopySide,
} from "./copy-side.js";
import { factsFromValues } from "./row-checks.js";

interface SequenceState {
  readonly sequence: string;
  readonly lastValue: number;
  readonly isCalled: boolean;
}

function toValue(value: unknown): DbValue {
  if (value instanceof Uint8Array && !Buffer.isBuffer(value)) return Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  return value as DbValue;
}

async function sequenceOf(q: DbQueryable, table: CopyTable): Promise<string> {
  const [row] = await q.query<{ name: string | null }>("SELECT pg_get_serial_sequence(?, ?) AS name", [quoteIdent(table.name), table.identity!.column]);
  if (!row?.name) throw new Error(`${table.name}.${table.identity!.column} has no sequence in the copy target.`);
  return row.name;
}

async function sequenceState(q: DbQueryable, sequence: string): Promise<SequenceState> {
  // 名前は pg_get_serial_sequence が返した、 引用の付いた名前。
  const [row] = await q.query<{ last_value: number; is_called: number }>(`SELECT last_value, is_called FROM ${sequence}`);
  return { sequence, lastValue: Number(row!.last_value), isCalled: Boolean(row!.is_called) };
}

export const POSTGRES_COPY_SIDE: CopySide = {
  kind: "postgres",
  async readPage(q, table, after) {
    const { where, params, orderBy } = pageClause(table, after);
    const columns = table.columns.map((column) => quoteIdent(column.name)).join(", ");
    const rows = await q.query(`SELECT ${columns} FROM ${quoteIdent(table.name)} ${where} ${orderBy} LIMIT ${table.pageSize}`, params);
    return rows.map((raw) => {
      const row = Object.fromEntries(table.columns.map((column) => [column.name, raw[column.name] ?? null]));
      return { row, facts: factsFromValues(table, row) };
    });
  },
  insertRows: (q, table, rows) => insertInBatches(q, table, rows, toValue),
  deleteRows,
  countRows,
  nullPrimaryKeys,
  async readCounter(q, table) {
    if (!table.identity) return null;
    const state = await sequenceState(q, await sequenceOf(q, table));
    return state.isCalled ? state.lastValue + 1 : state.lastValue;
  },
  async writeCounter(q, table, next) {
    await q.query("SELECT setval(CAST(? AS regclass), CAST(? AS bigint), false)", [await sequenceOf(q, table), next]);
  },
  selfReferenceIssues,
  async describe(q) {
    const rows = await q.query<{ table_name: string; column_name: string }>(
      "SELECT table_name, column_name FROM information_schema.columns WHERE table_schema = current_schema() ORDER BY table_name, ordinal_position",
    );
    const shape = new Map<string, string[]>();
    for (const row of rows) shape.set(row.table_name, [...(shape.get(row.table_name) ?? []), row.column_name]);
    return shape;
  },
  async readSequenceStates(q, tables) {
    const states: SequenceState[] = [];
    for (const table of tables) {
      if (table.identity) states.push(await sequenceState(q, await sequenceOf(q, table)));
    }
    return states;
  },
  async restoreSequenceStates(q, states) {
    for (const state of states as SequenceState[]) {
      await q.query(
        `SELECT setval(CAST(? AS regclass), CAST(? AS bigint), ${state.isCalled ? "true" : "false"})`,
        [state.sequence, state.lastValue],
      );
    }
  },
};
