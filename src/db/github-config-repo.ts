// GitHub 連携設定の key/value 永続化 repo (revisor-config-repo と対の構成)。
// 値の意味付け (どのキーが secret で暗号化必須か) は github/config.ts が持つ。
// ここは素の CRUD のみ (SRP)。
// @implements spec/feature/github-issue-workflow.md — 設定
//
// 読み取り (`get`) は表の写しから同期で返す (src/db/kv-config-table.ts)。 別のプロセスの書き込みは
// 定期の読み直し (5 秒) の後に見える。 書き込みは DB で行い、 書いた後に写しへ当てる。

import { kvConfigTable } from "./kv-config-table.js";
import type { DbQueryable } from "./port/types.js";

export interface GithubConfigRepo {
  get(key: string): string | null;
  set(key: string, value: string): Promise<void>;
  delete(key: string): Promise<void>;
  /** 値が expected のままなら value に置き換える。 置き換えたら true。 */
  compareAndSwap(key: string, expected: string | null, value: string | null): Promise<boolean>;
  /** 写しを読み終えたら resolve する。 */
  readonly ready: Promise<void>;
}

export function makeGithubConfigRepo(db: DbQueryable): GithubConfigRepo {
  const table = kvConfigTable(db, "github_config");
  return {
    ready: table.ready,
    get: (key) => table.peek(key),
    set: (key, value) => table.set(key, value),
    delete: (key) => table.delete(key),
    compareAndSwap: (key, expected, value) => table.compareAndSwap(key, expected, value),
  };
}
