// Revisor 連携設定の key/value 永続化 repo (slack-config-repo / SlackConfigRepo と対の構成)。
// 値の意味付け (どのキーが token で暗号化必須か等) は pr/revisor-config.ts が持つ。
// ここは素の CRUD のみ (SRP)。
// @implements spec/feature/revisor-local-pr-submission.md — 6. token
//
// 読み取り (`get`) は表の写しから同期で返す (src/db/kv-config-table.ts)。 別のプロセスの書き込みは
// 定期の読み直し (5 秒) の後に見える。 書き込みは DB で行い、 書いた後に写しへ当てる。

import { kvConfigTable } from "./kv-config-table.js";
import type { DbQueryable } from "./port/types.js";

export interface RevisorConfigRepo {
  get(key: string): string | null;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  /** 写しを読み終えたら resolve する。 */
  readonly ready: Promise<void>;
}

export function makeRevisorConfigRepo(db: DbQueryable): RevisorConfigRepo {
  const table = kvConfigTable(db, "revisor_config");
  return {
    ready: table.ready,
    get: (key) => table.peek(key),
    set: (key, value) => table.set(key, value),
    delete: (key) => table.delete(key),
  };
}
