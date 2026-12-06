/**
 * 相談者が送った公開 Notion / Google Drive・登録サイトのリンクの取得器の場所
 * (spec/feature/tech-consultation.md §6、 CC-CONSULT-INV-07、 2026-10-03 neco 指示)。
 *
 * 取得スクリプトの正本は相談フォルダの `_source/tools/fetch-link/fetch-link.mjs` (相談フォルダのリポが持つ)。
 * 相談 API の道具 fetch_link (api/consult-fetch-link-tool.ts) が、 Cc の中からこのスクリプトを実行する。
 * CLI の相談に渡していた許可 (permissions)・フックの env は 2026-12-06 に撤去した。
 *
 * 純関数。
 *
 * @implements SPEC-CONSULT-PROJECTLESS
 */

import { join } from "node:path";

const slash = (path: string) => path.replace(/\\/g, "/").replace(/\/$/, "");

/** 相談フォルダの取得スクリプト (前方スラッシュ。 スキルに書くコマンドと同じ形)。 */
export function consultFetchLinkScript(root: string): string {
  return slash(join(root, "_source", "tools", "fetch-link", "fetch-link.mjs"));
}
