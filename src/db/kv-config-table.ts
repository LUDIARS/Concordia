/**
 * key/value の設定の表 (`schema_meta`・`discord_config`・`slack_config`・`revisor_config`・`github_config`) を非同期の DB の口で読み書きする
 * (spec/design/db-port.md §9)。
 *
 * これらの表は 4 つのプロセス (core・chat-worker・workflow-worker・cost-worker) が読み書きし、 読み取りは
 * 同期の判定 (Discord のチャンネルの解決・ワークフローの有効など) から多く呼ばれる。 そこで:
 * - 同期の読み取り (`peek`・`peekAll`) は表の写しから返す。 写しは `ready` で読み、 自分の書き込みは
 *   書いた後に当て、 別のプロセスの書き込みは `startKvConfigRefresh` の間隔 (既定 5 秒) で読み直して拾う。
 * - 書き込み・比較して書く (`compareAndSwap`)・読んで書き戻す更新は、 写しではなく DB で行う。
 *   `transaction` の中の `get` は DB を読むので、 別のプロセスの書き込みを古い写しで上書きしない。
 *
 * 1 つの口に表ごとの写しは 1 つ (`kvConfigTable` が同じものを返す)。
 *
 * SRP: key/value の表 1 つの読み書きと、 その写しだけ。 値の意味付け (暗号化・scope) は呼ぶ側が持つ。
 */

import { isDbPort, queryOne } from "./port/db-port.js";
import type { DbPort, DbQueryable, DbTransaction } from "./port/types.js";

export type KvConfigTableName = "schema_meta" | "discord_config" | "slack_config" | "revisor_config" | "github_config";

/** トランザクションの中で使う口。 読み取りは DB を読む。 */
export interface KvConfigOps {
  get(key: string): Promise<string | null>;
  /** key が prefix で始まる行 (DB を読む)。 */
  list(prefix?: string): Promise<Array<{ key: string; value: string }>>;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  /** expected と同じときだけ value にする (null は「行が無い」)。 書いたら true。 */
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
}

const tables = new WeakMap<DbQueryable, Map<KvConfigTableName, KvConfigTable>>();

/** `kvConfigTransaction` で開いたトランザクションと、 そのコミットの後に写しへ当てる書き込み。 */
const afterCommit = new WeakMap<DbQueryable, Array<() => void>>();

/**
 * 設定の表を書くかもしれない書き込みのトランザクション。 中で `on(tx)` から書いた値は、 コミットの後に
 * 写しへ当てる (rollback されたら当てない)。 設定の表と別の表を 1 つのトランザクションで書くときに使う。
 */
export async function kvConfigTransaction<T>(db: DbPort, run: (tx: DbTransaction) => Promise<T>): Promise<T> {
  const callbacks: Array<() => void> = [];
  const result = await db.transaction(async (tx) => {
    afterCommit.set(tx, callbacks);
    try {
      return await run(tx);
    } finally {
      afterCommit.delete(tx);
    }
  }, { mode: "write" });
  for (const callback of callbacks) callback();
  return result;
}

/** その口の表の写し (1 つの口に表ごとに 1 つ)。 */
export function kvConfigTable(db: DbQueryable, table: KvConfigTableName): KvConfigTable {
  let byName = tables.get(db);
  if (!byName) {
    byName = new Map();
    tables.set(db, byName);
  }
  let found = byName.get(table);
  if (!found) {
    found = new KvConfigTable(db, table);
    byName.set(table, found);
  }
  return found;
}

/** その口で作った表の写しを、 別のプロセスの書き込みを拾うために定期で読み直す。 止める関数を返す。 */
export function startKvConfigRefresh(
  db: DbQueryable,
  intervalMs = 5_000,
  warn: (message: string) => void = () => undefined,
): () => void {
  let running = false;
  const timer = setInterval(() => {
    // 前の回が終わっていなければ次の回を飛ばす。
    if (running) return;
    running = true;
    const all = [...(tables.get(db)?.values() ?? [])];
    void Promise.all(all.map((table) => table.refresh()
      .catch((error: unknown) => warn(`${table.table} could not be refreshed: ${String(error)}`))))
      .finally(() => { running = false; });
  }, intervalMs);
  timer.unref?.();
  return () => clearInterval(timer);
}

export class KvConfigTable {
  private values = new Map<string, string>();
  /** 読み直しの順番。 後から始めた読み直し (と自分の書き込み) を、 先に始めた遅い読み直しで上書きしない。 */
  private refreshSeq = 0;
  private appliedSeq = 0;
  readonly ready: Promise<void>;

  constructor(private readonly db: DbQueryable, readonly table: KvConfigTableName) {
    this.ready = this.refresh();
    // 待つ側 (起動の流れ) には失敗のまま届く。 待たずに作っただけの所で未処理の拒否にしない。
    this.ready.catch(() => undefined);
  }

  /** 表を読み直して写しを入れ替える。 */
  async refresh(): Promise<void> {
    const seq = ++this.refreshSeq;
    const rows = await this.db.query<{ key: string; value: string }>(`SELECT key, value FROM ${this.table}`);
    if (seq < this.appliedSeq) return;
    this.appliedSeq = seq;
    this.values = new Map(rows.map((row) => [row.key, row.value]));
  }

  /** 写しの値。 */
  peek(key: string): string | null {
    return this.values.get(key) ?? null;
  }

  /** 写しの全行。 */
  peekAll(): ReadonlyMap<string, string> {
    return this.values;
  }

  /** DB を読む。 */
  async read(key: string): Promise<string | null> {
    return (await queryOne<{ value: string }>(this.db, `SELECT value FROM ${this.table} WHERE key = ?`, [key]))?.value ?? null;
  }

  async set(key: string, value: string): Promise<void> {
    await this.transaction((ops) => ops.set(key, value));
  }

  async delete(key: string): Promise<void> {
    await this.transaction((ops) => ops.delete(key));
  }

  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean> {
    return this.transaction((ops) => ops.compareAndSwap(key, expected, value));
  }

  /**
   * run を 1 つの書き込みのトランザクションで行い、 コミットの後に書いた値を写しへ当てる。
   * 口がすでにトランザクションの中の口なら、 その中で行う (写しへは書いた時点で当てる)。
   */
  async transaction<T>(run: (ops: KvConfigOps, tx: DbQueryable) => Promise<T>): Promise<T> {
    const db = this.db;
    if (!isDbPort(db)) return run(this.on(db), db);
    return kvConfigTransaction(db, (tx) => run(this.on(tx), tx));
  }

  /**
   * 呼ぶ側が開いたトランザクションの中で使う口。 `kvConfigTransaction` (と `transaction`) の中なら、
   * 写しへはコミットの後に当てる。 それ以外のトランザクションではコミットを知れないので、 写しへは書いた
   * 時点で当て、 そのトランザクションの後に読み直す (rollback されたら読み直しで戻る)。
   */
  on(tx: DbQueryable): KvConfigOps {
    const written = new Map<string, string | null>();
    const ops = this.ops(tx, written);
    const pending = afterCommit.get(tx);
    let queued = false;
    const apply = (): void => {
      if (pending) {
        // 何度書いても、 コミットの後に 1 度だけ当てる (written は最後の値を持つ)。
        if (!queued) pending.push(() => this.apply(written));
        queued = true;
        return;
      }
      this.apply(written);
      written.clear();
      // 口は呼び出しを並べるので、 この読み直しは呼ぶ側のトランザクションが終わった後に走る。
      void this.refresh().catch(() => undefined);
    };
    return {
      get: ops.get,
      list: ops.list,
      set: async (key, value) => { await ops.set(key, value); apply(); },
      delete: async (key) => { await ops.delete(key); apply(); },
      compareAndSwap: async (key, expected, value) => {
        const swapped = await ops.compareAndSwap(key, expected, value);
        apply();
        return swapped;
      },
    };
  }

  private apply(written: ReadonlyMap<string, string | null>): void {
    if (written.size === 0) return;
    this.appliedSeq = ++this.refreshSeq;
    for (const [key, value] of written) {
      if (value === null) this.values.delete(key);
      else this.values.set(key, value);
    }
  }

  private ops(tx: DbQueryable, written: Map<string, string | null>): KvConfigOps {
    const table = this.table;
    const get = async (key: string): Promise<string | null> => {
      if (written.has(key)) return written.get(key) ?? null;
      return (await queryOne<{ value: string }>(tx, `SELECT value FROM ${table} WHERE key = ?`, [key]))?.value ?? null;
    };
    const set = async (key: string, value: string): Promise<void> => {
      await tx.exec(
        `INSERT INTO ${table} (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value`,
        [key, value],
      );
      written.set(key, value);
    };
    const del = async (key: string): Promise<void> => {
      await tx.exec(`DELETE FROM ${table} WHERE key = ?`, [key]);
      written.set(key, null);
    };
    return {
      get,
      async list(prefix = "") {
        const rows = await tx.query<{ key: string; value: string }>(`SELECT key, value FROM ${table}`);
        const merged = new Map(rows.map((row) => [row.key, row.value]));
        for (const [key, value] of written) {
          if (value === null) merged.delete(key);
          else merged.set(key, value);
        }
        return [...merged].filter(([key]) => key.startsWith(prefix)).map(([key, value]) => ({ key, value }));
      },
      set,
      delete: del,
      async compareAndSwap(key, expected, value) {
        if (expected === null) {
          if (value === null) return (await get(key)) === null;
          const inserted = await tx.exec(`INSERT INTO ${table} (key, value) VALUES (?, ?) ON CONFLICT(key) DO NOTHING`, [key, value]);
          if (inserted.changes === 1) written.set(key, value);
          return inserted.changes === 1;
        }
        if (value === null) {
          const removed = await tx.exec(`DELETE FROM ${table} WHERE key = ? AND value = ?`, [key, expected]);
          if (removed.changes === 1) written.set(key, null);
          return removed.changes === 1;
        }
        const updated = await tx.exec(`UPDATE ${table} SET value = ? WHERE key = ? AND value = ?`, [value, key, expected]);
        if (updated.changes === 1) written.set(key, value);
        return updated.changes === 1;
      },
    };
  }
}
