/**
 * 初期指示に依頼文だけを渡す委託か (Cc の協調文脈・完了報告の案内・ドメインの前置きを載せない)。
 *
 * 委託先が Cc へ完了を報告しないので、呼び出し元が `/v1/knowledge-flow/runs/*` で開始を見て閉じる。
 */

import { isTendentiaGrokCallName } from "../personal-contract/tendentia-grok.js";
import { isKnowledgeArticleCallName } from "./knowledge-article-templates.js";

export function isBriefOnlyCallName(callName: string): boolean {
  return isKnowledgeArticleCallName(callName) || isTendentiaGrokCallName(callName);
}
