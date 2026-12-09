// Slack 連携設定の key/value 永続化 repo (discord_config / DiscordConfigRepo と対の構成)。
// 値の意味付け (どのキーが token で暗号化必須か等) は slack/config.ts が持つ。
// ここは素の CRUD のみ (SRP)。
//
// 読み取り (`get`・`all`) は表の写しから同期で返す (src/db/kv-config-table.ts)。 別のプロセスの書き込みは
// 定期の読み直し (5 秒) の後に見える。 書き込みと比較して書く (`compareAndSwap`) は DB で行う。

import { kvConfigTable, type KvConfigOps } from "./kv-config-table.js";
import type { DbQueryable } from "./port/types.js";

export interface SlackConfigRepo {
  get(key: string): string | null;
  /** 写しではなく DB を読む。 */
  read(key: string): Promise<string | null>;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
  all(): Record<string, string>;
  /** 呼ぶ側が開いたトランザクションの中で書く口。 */
  on(tx: DbQueryable): Omit<KvConfigOps, "list">;
  /** 複数のキーの書き込みを 1 つの書き込みのトランザクションで行う。 run の中では ops だけを使う。 */
  transaction<T>(run: (ops: Omit<KvConfigOps, "list">) => Promise<T>): Promise<T>;
  /** 写しを読み終えたら resolve する。 */
  readonly ready: Promise<void>;
}

export function makeSlackConfigRepo(db: DbQueryable): SlackConfigRepo {
  const table = kvConfigTable(db, "slack_config");
  return {
    ready: table.ready,
    get: (key) => table.peek(key),
    read: (key) => table.read(key),
    set: (key, value) => table.set(key, value),
    delete: (key) => table.delete(key),
    compareAndSwap: (key, expected, value) => table.compareAndSwap(key, expected, value),
    on: (tx) => table.on(tx),
    transaction: (run) => table.transaction((ops) => run(ops)),
    all() {
      const out: Record<string, string> = {};
      for (const [key, value] of table.peekAll()) out[key] = value;
      return out;
    },
  };
}
