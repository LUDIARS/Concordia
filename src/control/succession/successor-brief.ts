/**
 * 後継セッション (relictor / handover / リポ担当) へ届ける依頼文の見出し・source・本文の組み立て。
 *
 * 起動引数のファイルと登録後の inject は同じ文でなければならない (Lictor が本文の一致で
 * 重複を除く) ので、 両方がここを通る。 リポ担当の依頼文は repo-brief.ts が担当であることの
 * 前置きを付けて組むので、 見出しは付けない。
 *
 * @implements spec/feature/launch-brief-delivery.md §1
 * @implements spec/feature/session-auto-succession.md §3.4
 */

import type { PendingRelictorKind } from "../pending-relictor.js";
import { REPO_AGENT_BRIEF_INJECT_SOURCE } from "./repo-agent-service.js";

/** /co-relictor で再起動した新セッションへ流す引き継ぎ inject の source。 */
export const RELICTOR_INJECT_SOURCE = "auto:relictor-handoff";
export const RELICTOR_REINJECT_HEADER =
  "【Lictor 再起動・引き継ぎ】前のセッションを最新 Lictor で再起動しました。" +
  "直前にこのチャンネルへ投稿した引き継ぎ資料 (🔁) に従って作業を続行してください。" +
  "細部は前セッションのチャンネル / Slack スレッド履歴を遡れば確認できます。\n\n";

/** /co-handover で移行した次セッションへ流す引き継ぎ inject の source と文言。 */
export const HANDOVER_INJECT_SOURCE = "auto:handover-handoff";
export const HANDOVER_REINJECT_HEADER =
  "【セッション移行・引き継ぎ】前のセッションからこのセッションへ作業を移行しました。" +
  "直前にチャンネルへ投稿された引き継ぎ資料 (🤝) に従って作業を続行してください。" +
  "細部は前セッションのチャンネル / Slack スレッド履歴を遡れば確認できます。\n\n";

export function successorReinject(kind: PendingRelictorKind): { header: string; source: string } {
  switch (kind) {
    case "handover":
      return { header: HANDOVER_REINJECT_HEADER, source: HANDOVER_INJECT_SOURCE };
    case "repo-agent":
      return { header: "", source: REPO_AGENT_BRIEF_INJECT_SOURCE };
    case "relictor":
      return { header: RELICTOR_REINJECT_HEADER, source: RELICTOR_INJECT_SOURCE };
  }
}

/** 子へ届ける本文と source。 */
export function buildSuccessorBrief(kind: PendingRelictorKind, handoff: string): { text: string; source: string } {
  const { header, source } = successorReinject(kind);
  return { text: `${header}${handoff}`, source };
}
