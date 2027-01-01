/** 会話の画面に出す決まった文。サーバーの語 (error・reason・state) を、普通の言葉の 1 行にする。 */
import { explainError } from "../../lib/cc-request.js";

const ERROR_TEXT: Record<string, string> = {
  assistant_chat_disabled: "Cc の AI との会話は、この Cc では使えません (設定で切ってあります)。",
  session_chat_disabled: "セッションとの会話は、この Cc では使えません (設定で切ってあります)。",
  sign_in_required: "サインインした画面から使えます。",
  site_offline: "Nexus とつながっていません。",
  owner_only: "自分のセッションだけと話せます。",
  session_ended: "このセッションは終わっています。",
  busy: "まだ答えている途中です。終わってから送ってください。",
  too_many_sessions: "Cc の AI との会話を開きすぎています。使わない会話を終えてください。",
  secret_shape: "鍵やトークンのような文字が入っているので、送りませんでした。消してから送ってください。",
  not_found: "この会話は見つかりません。",
};

export function chatErrorText(error: unknown): string {
  return explainError(error, ERROR_TEXT);
}

export const UNCERTAIN_TEXT = "届いたか分かりません。会話に出ていないか確かめてから、送り直してください。";

const REJECTED_TEXT: Record<string, string> = {
  not_owner: "自分のセッションではないので、断られました。",
  not_found: "セッションが見つからず、断られました。",
  ended: "セッションが終わっていて、断られました。",
  busy: "セッションが忙しく、断られました。",
  already_answered: "もう答えが済んでいます。",
  not_supported: "この Nexus は、この操作に対応していません。",
  too_long: "文が長すぎて、断られました。",
};

export function rejectedText(reason: string | null | undefined): string {
  return (reason && Object.hasOwn(REJECTED_TEXT, reason) && REJECTED_TEXT[reason]) || "断られました。";
}

const OPEN_REJECTED_TEXT: Record<string, string> = {
  // 切ってある・頼みの形が違う・AI を起動できない、のどれかで、Nexus は区別を知らせない
  not_supported: "Nexus が会話を開けませんでした。Nexus の設定で Cc の AI との会話が切ってあるか、AI を起動できていません。",
  start_failed: "Nexus の PC で、AI を起動できませんでした。その PC で AI の準備を確かめてください。",
  not_owner: "自分の Nexus ではないので、断られました。",
  busy: "Nexus が忙しく、開けませんでした。あとでもう一度押してください。",
  no_answer: "Nexus から返事がありません。Cc の AI との会話にまだ対応していないかもしれません。",
};

/** Cc の AI との会話を開けなかった理由。 */
export function openFailedText(reason: string | null | undefined): string {
  return (reason && Object.hasOwn(OPEN_REJECTED_TEXT, reason) && OPEN_REJECTED_TEXT[reason]) || "会話を開けませんでした。";
}

const CLOSED_TEXT: Record<string, string> = {
  ended: "このセッションは終わりました。",
  not_found: "このセッションは、もう Nexus にありません。",
  not_owner: "自分のセッションではないので、見られません。",
  not_supported: "この Nexus は会話に対応していません。",
};

export function closedText(reason: string | null): string {
  return (reason && Object.hasOwn(CLOSED_TEXT, reason) && CLOSED_TEXT[reason]) || "この会話は閉じています。";
}

const STATE_TEXT: Record<string, string> = {
  active: "動いています",
  open: "開いています",
  idle: "手が空いています",
  waiting: "返事を待っています",
  ended: "終わりました",
  archived: "片付け済み",
  unknown: "様子が分かりません",
};

/** Cc の AI との会話の名前。題は Nexus から届かないので、開いた時刻で見分ける。 */
export function assistantTitle(openedAt: string | null | undefined): string {
  const at = openedAt ? new Date(openedAt) : null;
  if (!at || Number.isNaN(at.getTime())) return "Cc の AI との会話";
  return `${at.toLocaleString("ja-JP", { month: "numeric", day: "numeric", hour: "2-digit", minute: "2-digit" })} に開いた会話`;
}

export function stateText(state: string | null | undefined): string {
  return (state && Object.hasOwn(STATE_TEXT, state) && STATE_TEXT[state]) || STATE_TEXT.unknown!;
}
