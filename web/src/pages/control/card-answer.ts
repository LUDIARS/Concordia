/**
 * 判断カードに、この画面で答えられるか・どう答えるか。
 * 答えられる出所と文は C++ 版の口 (`POST /v1/control/cards/:id/answer`) に合わせる。
 *
 * @implements spec/feature/cc-web-screens.md — 判断カードに答える
 */
import { ccRequest } from "../../lib/cc-request.js";
import { sessionChatPath } from "../chat/PeerList.js";
import type { ControlCardView } from "./controlApi.js";

export const ANSWER_MAX_CHARS = 2_000;
const NEXUS_PREFIX = "nexus-judgment:";
const TRIAGE_PREFIX = "actio-triage:";
const AUTO_LOOP_PREFIX = "auto-loop:";

export interface AnswerOption { label: string; /** 送る前に確かめる文 (元に戻しにくい答えだけ)。 */ confirm?: string }
export type AnswerForm =
  | { kind: "options"; who: string; options: AnswerOption[] }
  | { kind: "text"; who: string; confirm: string }
  /** 承認と断るのボタン。文を書けば、条件付きの承認になる。 */
  | { kind: "approval"; who: string; confirm: string }
  | { kind: "blocked"; why: string };

/** native/src/taskflow/runtime.hpp の kTriageApproveOption・kTriageHoldOption と同じ文。 */
const TRIAGE_OPTIONS: AnswerOption[] = [
  { label: "対象を cancelled にする", confirm: "対象のタスクを全部、取り消し (cancelled) にします。よいですか？" },
  { label: "保留する" },
];

/** この画面で答えられないカードは null (今までどおり、答える場所へのリンクだけを出す)。 */
export function answerForm(card: ControlCardView): AnswerForm | null {
  if (card.state !== "open") return null;
  if (card.source_kind.startsWith(TRIAGE_PREFIX)) return { kind: "options", who: "管理者だけが答えられます。", options: TRIAGE_OPTIONS };
  if (card.source_kind.startsWith(AUTO_LOOP_PREFIX)) {
    return { kind: "approval", who: "管理者か、オートループの持ち主だけが答えられます。断ると、中身が変わるまで選ばれません。", confirm: "承認すると、この作業を Nexus へ渡します。よいですか？" };
  }
  if (!card.source_kind.startsWith(NEXUS_PREFIX)) return null;
  if (!card.owner_user_id || card.owner_user_id.startsWith("nexus-site:")) {
    return { kind: "blocked", why: "拠点の持ち主が Cc に登録されていないので、ここでは答えられません。" };
  }
  // Nexus のカードは、元に戻せない判断かどうかが Cc に届かない。だから毎回確かめる。
  return { kind: "text", who: "このカードの持ち主本人だけが答えられます。", confirm: "この答えを Nexus へ送ります。作業はこの答えで進みます。よいですか？" };
}

/** 条件を書いた承認。native/src/auto_loop/gate.cpp が読む形。 */
export const approvalAnswer = (condition: string): string => (condition.trim() ? `承認: ${condition.trim()}` : "承認");
export const DECLINE_ANSWER = "断る";
export const CONDITION_MAX_CHARS = ANSWER_MAX_CHARS - approvalAnswer("x").length + 1;

/** Nexus のカードなら、そのセッションとの会話の道。 */
export function cardConversation(card: ControlCardView): string | null {
  if (!card.session_id || !card.source_kind.startsWith(NEXUS_PREFIX)) return null;
  return sessionChatPath(card.source_kind.slice(NEXUS_PREFIX.length), card.session_id);
}

export const ANSWER_ERRORS: Record<string, string> = {
  owner_only: "このカードの持ち主本人だけが答えられます。持ち主でサインインした画面から答えてください。",
  card_not_open: "このカードはもう閉じています。",
  card_not_found: "このカードはもうありません。",
  not_nexus_card: "このカードには、ここから答えられません。",
  answer_unclear: "承認か断りかを読み取れませんでした。カードは開いたままです。",
  auto_loop_disabled: "オートループが切なので、答えを受けられません。",
  human_only: "人だけが答えられます。",
  answers_unavailable: "この Cc では、カードの答えを受けられません。",
};

/** 管理トークンは覚えていれば付ける (持ち主の確かめには使われない)。棚卸しと、持ち主の無いオートループのカードは管理トークンが要るので、無ければ入力を求める。 */
export function postCardAnswer(card: ControlCardView, answer: string): Promise<{ ok: boolean }> {
  const needsToken = card.source_kind.startsWith(TRIAGE_PREFIX) || (card.source_kind.startsWith(AUTO_LOOP_PREFIX) && !card.owner_user_id);
  const admin = needsToken ? "ask" : "saved";
  return ccRequest(`/v1/control/cards/${encodeURIComponent(card.id)}/answer`, { method: "POST", body: { answer }, admin });
}
