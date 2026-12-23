// TS 版の移行 (src/db/schema.ts) と repository を、better-sqlite3 を入れずに node:sqlite の上で本物のまま動かすための薄い口。
// openTsDb() はメモリの DB に TS 版の移行を全部当て、repository が受ける DbQueryable の形と生の接続を返す。
// ts-loader を register した後に呼ぶ。
import { DatabaseSync } from "node:sqlite";

// better-sqlite3 のうち移行が使う分
function legacy(raw) {
  const statement = (sql) => {
    const stmt = raw.prepare(sql);
    let pluck = false;
    const shape = (row) => (row === undefined ? undefined : pluck ? Object.values(row)[0] : { ...row });
    const args = (values) => (values.length === 1 && Array.isArray(values[0]) ? values[0] : values).map((v) => (v === undefined ? null : typeof v === "boolean" ? Number(v) : v));
    const self = {
      pluck: (on = true) => ((pluck = on), self),
      all: (...values) => stmt.all(...args(values)).map(shape),
      get: (...values) => shape(stmt.get(...args(values))),
      run: (...values) => stmt.run(...args(values)),
      iterate: (...values) => stmt.all(...args(values)).map(shape)[Symbol.iterator](),
    };
    return self;
  };
  let depth = 0;
  const transaction = (fn) => {
    const run = (...values) => {
      if (depth > 0) return fn(...values);
      raw.exec("BEGIN IMMEDIATE");
      depth += 1;
      try {
        const result = fn(...values);
        raw.exec("COMMIT");
        return result;
      } catch (error) {
        raw.exec("ROLLBACK");
        throw error;
      } finally {
        depth -= 1;
      }
    };
    return Object.assign(run, { immediate: run, deferred: run, exclusive: run });
  };
  return {
    prepare: statement,
    exec: (sql) => void raw.exec(sql),
    pragma: (text, options) => {
      const rows = raw.prepare(`PRAGMA ${text}`).all().map((row) => ({ ...row }));
      return options?.simple ? (rows[0] ? Object.values(rows[0])[0] : undefined) : rows;
    },
    transaction,
    function: (name, options, fn) => void raw.function(name, typeof options === "function" ? {} : options, typeof options === "function" ? options : fn),
    get inTransaction() { return depth > 0; },
    close: () => raw.close(),
  };
}

export async function openTsDb(load) {
  const raw = new DatabaseSync(":memory:");
  const database = legacy(raw);
  const { applyMigrations } = await load("db/schema.ts");
  applyMigrations(database);
  const handle = {
    kind: "sqlite",
    query: async (sql, params = []) => database.prepare(sql).all(...params),
    exec: async (sql, params = []) => ({ changes: Number(database.prepare(sql).run(...params).changes) }),
    transaction: async (options, run) => {
      const body = typeof options === "function" ? options : run;
      raw.exec("BEGIN IMMEDIATE");
      try {
        const result = await body({ ...handle, transaction: undefined, mode: "write" });
        raw.exec("COMMIT");
        return result;
      } catch (error) {
        raw.exec("ROLLBACK");
        throw error;
      }
    },
  };
  return { db: handle, raw, database };
}

// 移行を全部当てた後の表の形 (C++ 版が無い DB に作る表と照らす)
export function tableColumns(raw, table) {
  return raw.prepare(`PRAGMA table_info(${table})`).all().map(({ name, type, notnull, dflt_value, pk }) => ({ name, type, notnull, dflt_value, pk }));
}
