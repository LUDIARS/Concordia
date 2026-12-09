import { kvConfigTable, type KvConfigTable } from "../db/kv-config-table.js";
import type { DbQueryable } from "../db/port/types.js";
import type { SecretBox } from "../shared/secret-box.js";
import { isEncrypted } from "../shared/secret-box.js";

/**
 * 設定 (`schema_meta` の key/value) の読み書きの口 (spec/design/db-port.md §9)。
 *
 * 設定は 4 つのプロセス (core・chat-worker・workflow-worker・cost-worker) が読み書きし、 読み取りは同期の
 * 判定 (ワークフローの有効・ワークスペースの場所など 200 か所を超える) から呼ばれる。 そこで:
 * - 同期の読み取り (`get`・`getBoolean`) は、 表の写しから返す。 写しは `ready` で読み、 自分の書き込みは
 *   コミットの後に直し、 別のプロセスの書き込みは `startKvConfigRefresh` の間隔で読み直して拾う
 *   (src/db/kv-config-table.ts)。
 * - 書き込み (`set`・`delete`・`setBoolean`) は口で DB へ書く。
 * - 読んで書き戻す更新は `transaction` で行う。 中の `get` は写しではなく DB を読む。 書き込みの
 *   トランザクション (SQLite の `BEGIN IMMEDIATE`) の中で読み直すので、 別のプロセスの書き込みと
 *   重なっても、 片方の書き込みを古い値で上書きしない。
 */
export interface SettingsReader {
  /** 写しの値 (別のプロセスの書き込みは `startKvConfigRefresh` の間隔の後に見える)。 */
  get(key: string): string | null;
  getBoolean(key: string, fallback: boolean): boolean;
}

export interface SettingsWriter {
  set(key: string, value: string): Promise<void>;
  /**
   * 上書きを消して env / 既定へ戻す。 空文字を書くのではなく行ごと消す
   * (空文字が残ると 「DB 由来の空値」 として env フォールバックを塞いでしまう)。
   */
  delete(key: string): Promise<void>;
  setBoolean(key: string, value: boolean): Promise<void>;
}

/** トランザクションの中の口。 読み取りは DB を読む。 */
export interface SettingsTransaction extends SettingsWriter {
  get(key: string): Promise<string | null>;
  getBoolean(key: string, fallback: boolean): Promise<boolean>;
  /** 同じトランザクションで別の表 (discord_config など) を読み書きするための口。 */
  readonly db: DbQueryable;
}

export interface SettingsStore extends SettingsReader, SettingsWriter {
  /** 写しではなく DB を読む。 */
  read(key: string): Promise<string | null>;
  /** 読んで書き戻す更新を、 1 つの書き込みのトランザクションで行う。 run の中では tx だけを使い、 DB 以外を待たない。 */
  transaction<T>(run: (tx: SettingsTransaction) => Promise<T>): Promise<T>;
}

function readBoolean(raw: string | null, fallback: boolean): boolean {
  return raw === null ? fallback : raw === "1" || raw === "true";
}

/**
 * `schema_meta` を口で読み書きする。 写しはその口の `schema_meta` の写し (`kvConfigTable`) を共有するので、
 * 同じ口から何度作っても写しは 1 つ。 別のプロセスの書き込みは `startKvConfigRefresh` で拾う。
 */
export class PortSettingsStore implements SettingsStore {
  private readonly table: KvConfigTable;
  readonly ready: Promise<void>;

  constructor(db: DbQueryable) {
    this.table = kvConfigTable(db, "schema_meta");
    this.ready = this.table.ready;
  }

  get(key: string): string | null {
    return this.table.peek(key);
  }

  getBoolean(key: string, fallback: boolean): boolean {
    return readBoolean(this.get(key), fallback);
  }

  read(key: string): Promise<string | null> {
    return this.table.read(key);
  }

  async set(key: string, value: string): Promise<void> {
    await this.table.set(key, value);
  }

  async delete(key: string): Promise<void> {
    await this.table.delete(key);
  }

  async setBoolean(key: string, value: boolean): Promise<void> {
    await this.set(key, value ? "1" : "0");
  }

  transaction<T>(run: (tx: SettingsTransaction) => Promise<T>): Promise<T> {
    return this.table.transaction((ops, db) => {
      const tx: SettingsTransaction = {
        db,
        get: (key) => ops.get(key),
        getBoolean: async (key, fallback) => readBoolean(await ops.get(key), fallback),
        set: (key, value) => ops.set(key, value),
        delete: (key) => ops.delete(key),
        setBoolean: (key, value) => ops.set(key, value ? "1" : "0"),
      };
      return run(tx);
    });
  }
}

/** テストと、 DB を持たない構成のための、 メモリの中だけの設定。 */
export class MemorySettingsStore implements SettingsStore {
  private readonly values: Map<string, string>;

  /** Map を渡すと、 その Map をそのまま値の置き場にする (テストが中身を覗くため)。 */
  constructor(initial: Record<string, string> | Map<string, string> = {}) {
    this.values = initial instanceof Map ? initial : new Map(Object.entries(initial));
  }

  get(key: string): string | null { return this.values.get(key) ?? null; }
  getBoolean(key: string, fallback: boolean): boolean { return readBoolean(this.get(key), fallback); }
  async read(key: string): Promise<string | null> { return this.get(key); }
  async set(key: string, value: string): Promise<void> { this.values.set(key, value); }
  async delete(key: string): Promise<void> { this.values.delete(key); }
  async setBoolean(key: string, value: boolean): Promise<void> { await this.set(key, value ? "1" : "0"); }

  async transaction<T>(run: (tx: SettingsTransaction) => Promise<T>): Promise<T> {
    // 失敗したら書いた値を戻す (DB のトランザクションと同じく、 半分だけ残さない)。
    const before = new Map(this.values);
    const tx: SettingsTransaction = {
      db: memoryDbUnavailable,
      get: async (key) => this.get(key),
      getBoolean: async (key, fallback) => this.getBoolean(key, fallback),
      set: (key, value) => this.set(key, value),
      delete: (key) => this.delete(key),
      setBoolean: (key, value) => this.setBoolean(key, value),
    };
    try {
      return await run(tx);
    } catch (error) {
      this.values.clear();
      for (const [key, value] of before) this.values.set(key, value);
      throw error;
    }
  }
}

const memoryDbUnavailable: DbQueryable = {
  kind: "sqlite",
  query: () => Promise.reject(new Error("MemorySettingsStore has no database")),
  exec: () => Promise.reject(new Error("MemorySettingsStore has no database")),
};

/**
 * Cc のユーザー設定を schema_meta に暗号化して保存するアダプタ。
 *
 * 既存の平文は最初の読出し時に暗号化し直す。設定を捨てたり既定値へ黙って
 * フォールバックしたりせず、鍵違い・改竄は呼出元へ明示的に伝える。
 */
export class EncryptedSettingsStore implements SettingsStore {
  /** 暗号化し直しを走らせているキー (同じキーを重ねて書かない)。 */
  private readonly reencrypting = new Set<string>();

  constructor(
    private readonly inner: SettingsStore,
    private readonly secretBox: SecretBox,
    private readonly warn: (message: string) => void = () => undefined,
  ) {}

  get(key: string): string | null {
    const stored = this.inner.get(key);
    if (stored === null) return null;
    if (!isEncrypted(stored)) {
      this.reencrypt(key, stored);
      return stored;
    }
    return this.decrypt(key, stored);
  }

  async read(key: string): Promise<string | null> {
    const stored = await this.inner.read(key);
    if (stored === null) return null;
    if (!isEncrypted(stored)) {
      this.reencrypt(key, stored);
      return stored;
    }
    return this.decrypt(key, stored);
  }

  async set(key: string, value: string): Promise<void> {
    await this.inner.set(key, this.secretBox.encrypt(value));
  }

  async delete(key: string): Promise<void> {
    await this.inner.delete(key);
  }

  async transaction<T>(run: (tx: SettingsTransaction) => Promise<T>): Promise<T> {
    return this.inner.transaction((inner) => {
      const tx: SettingsTransaction = {
        db: inner.db,
        get: async (key) => {
          const stored = await inner.get(key);
          if (stored === null) return null;
          if (!isEncrypted(stored)) {
            // 同じトランザクションで暗号化し直す (読み直した値なので別のプロセスの書き込みを消さない)。
            await inner.set(key, this.secretBox.encrypt(stored));
            return stored;
          }
          return this.decrypt(key, stored);
        },
        getBoolean: async (key, fallback) => readBoolean(await tx.get(key), fallback),
        set: (key, value) => inner.set(key, this.secretBox.encrypt(value)),
        delete: (key) => inner.delete(key),
        setBoolean: (key, value) => tx.set(key, value ? "1" : "0"),
      };
      return run(tx);
    });
  }

  getBoolean(key: string, fallback: boolean): boolean {
    return readBoolean(this.get(key), fallback);
  }

  async setBoolean(key: string, value: boolean): Promise<void> {
    await this.set(key, value ? "1" : "0");
  }

  private decrypt(key: string, stored: string): string {
    try {
      return this.secretBox.decrypt(stored);
    } catch {
      throw new Error(`cannot decrypt persisted setting: ${key}`);
    }
  }

  /**
   * 平文で残っている値を暗号化し直す。 同期の読み取りから呼ばれるので待たずに走らせ、 失敗は記録だけする
   * (読み取りの結果は平文のまま返せる)。 書き込みのトランザクションで読み直し、 まだ同じ平文のときだけ書く。
   */
  private reencrypt(key: string, plain: string): void {
    if (this.reencrypting.has(key)) return;
    this.reencrypting.add(key);
    void this.inner.transaction(async (tx) => {
      if (await tx.get(key) === plain) await tx.set(key, this.secretBox.encrypt(plain));
    })
      .catch((error: unknown) => this.warn(`setting ${key} could not be re-encrypted: ${String(error)}`))
      .finally(() => this.reencrypting.delete(key));
  }
}
