/**
 * Sidecar 振り分け分類器の既定実装 (規則ベース)。
 *
 * 決定的条件 (route-policy.ts) で決まらない依頼だけがここへ来る:
 * - 境界の定まった種類だが large → 親保持 (委任の固定費と手戻りが見合わない)
 * - 種類が other で large → 親保持
 * - 種類が other で small / medium → 自信なし (親保持へ倒し、誤判定として数えられるよう記録に残す)
 *
 * LLM 分類器へ差し替える場合は同じ口 (SidecarRouteClassifier) を実装して注入する。
 * 分類器は許可や範囲を広げない — 自信が無いときは必ず親保持に倒れる (route-policy 側の保証)。
 * 無効化は env CONCORDIA_SIDECAR_CLASSIFIER=off (bootstrap で null を注入する)。
 *
 * @implements spec/feature/astra-with-sidecar.md §モデル選択と委任契約
 */

import type { SidecarRouteClassifier } from "./route-policy.js";

export const RULE_BASED_CLASSIFIER_MODEL = "rule-based-v1";

export function createRuleBasedSidecarClassifier(): SidecarRouteClassifier {
  return {
    async classify(input) {
      if (input.size === "large") {
        return { route: "parent", confident: true, model: RULE_BASED_CLASSIFIER_MODEL };
      }
      // other の small / medium は種類だけでは境界の確かさが読めない。
      // sidecar へ倒さず、自信なしとして親保持 + 記録に残す。
      return { route: "parent", confident: false, model: RULE_BASED_CLASSIFIER_MODEL };
    },
  };
}
