/**
 * 起動時の依頼文が届いたかの判定と、 通知の文面 (純関数)。
 *
 * 通知には依頼文の本文を載せない (INV-1)。
 *
 * @implements spec/feature/launch-brief-delivery.md §2
 */

/** 子の登録から (再送後は再送から) 到達を待つ時間。 Lictor の委託 prompt の再試行 (45 秒 × 3) より長くする。 */
export const LAUNCH_BRIEF_DEADLINE_SEC = 180;
/** 喪失の event を受けてから未着と判定するまでの猶予。 */
export const LAUNCH_BRIEF_LOSS_GRACE_SEC = 10;
/** 起動直後の保留で期限を延ばす回数の上限。 */
export const LAUNCH_BRIEF_MAX_HOLD_EXTENSIONS = 3;

/** Lictor が引数で渡した起動の最初の user 発言に含まれるファイル名。 */
const LAUNCH_ARGUMENT_FILE_NAME = "initial-prompt.md";
/** 依頼文の照合に使う先頭の文字数。 */
const SNIPPET_CHARS = 80;
/** Lictor が委託の初回指示ファイルを打鍵するときの source。 */
const DELEGATION_PROMPT_SOURCE = "delegation-prompt";

export const LAUNCH_BRIEF_RESEND_HEADER =
  "【再送】依頼文が届いた記録がないため、同じ依頼文を送り直します。" +
  "すでに受け取っている場合は重ねて実行しないでください。\n\n";

function normalize(text: string): string {
  // eslint-disable-next-line no-control-regex -- 端末制御文字を意図的に落とす
  return text.replace(/\x1b\[[0-9;?]*[ -/]*[@-~]/g, "").replace(/[\x00-\x08\x0b-\x1f\x7f]/g, "").replace(/\s+/g, " ").trim();
}

/** user 発言のどれかが依頼文 (本文の先頭、 または引数渡しの指示) を含むか。 */
export function hasBriefArrived(userTexts: readonly string[], briefTexts: readonly string[]): boolean {
  const snippets = briefTexts.map((text) => normalize(text).slice(0, SNIPPET_CHARS)).filter(Boolean);
  return userTexts.some((raw) => {
    if (raw.includes(LAUNCH_ARGUMENT_FILE_NAME)) return true;
    const text = normalize(raw);
    return snippets.some((snippet) => text.includes(snippet));
  });
}

export type LaunchBriefVerdict = "arrived" | "wait" | "undelivered" | "unconfirmed";

export function judgeLaunchBrief(input: {
  userTexts: readonly string[];
  briefTexts: readonly string[];
  now: number;
  dueAt: number;
  /** Lictor が依頼文の喪失を知らせてきたか。 */
  lossReported: boolean;
}): LaunchBriefVerdict {
  if (hasBriefArrived(input.userTexts, input.briefTexts)) return "arrived";
  if (input.now < input.dueAt) return "wait";
  // user 発言があるのに依頼文が見当たらないときは、 二重実行を避けて送り直さない。
  return input.lossReported || input.userTexts.length === 0 ? "undelivered" : "unconfirmed";
}

export type LaunchBriefSignal =
  | { kind: "ignore" }
  /** 依頼文が失われた。 猶予の後も届いていなければ送り直す。 */
  | { kind: "lost"; reason: string }
  /** 終了中で捨てられた。 送り直しても届かない。 */
  | { kind: "abandoned"; reason: string }
  /** 起動直後の保留。 期限を延ばす。 */
  | { kind: "held" }
  /** 起動引数で渡せなかった。 打鍵経路の到達を待つ。 `notify` は想定外の理由だけ true。 */
  | { kind: "fallback"; reason: string; notify: boolean };

/** 識別子として通知に載せてよい値だけを通す。 */
function label(value: unknown): string {
  return typeof value === "string" && /^[A-Za-z0-9._:@-]{1,64}$/.test(value.trim()) ? value.trim() : "unknown";
}

const EXPECTED_FALLBACK_REASONS = new Set(["provider-unsupported", "file-too-large"]);

export function classifyLaunchBriefEvent(
  eventKind: string,
  payload: Record<string, unknown>,
  brief: { source: string; hasPromptFile: boolean },
): LaunchBriefSignal {
  if (eventKind === "lictor.initial_prompt.fallback") {
    const reason = label(payload.reason);
    return { kind: "fallback", reason, notify: !EXPECTED_FALLBACK_REASONS.has(reason) };
  }
  if (eventKind === "lictor.inject.held_startup") return { kind: "held" };
  if (eventKind !== "lictor.inject.unsubmitted" && eventKind !== "lictor.inject.dropped") return { kind: "ignore" };
  // 起動時の案内など別の inject の喪失で依頼文を送り直さない。
  const source = payload.source;
  const about = source === brief.source || (brief.hasPromptFile && source === DELEGATION_PROMPT_SOURCE);
  if (!about) return { kind: "ignore" };
  if (eventKind === "lictor.inject.unsubmitted") return { kind: "lost", reason: "unsubmitted" };
  if (payload.event_type !== undefined && payload.event_type !== "session.inject") return { kind: "ignore" };
  const reason = label(payload.reason);
  return reason === "session_ending" ? { kind: "abandoned", reason } : { kind: "lost", reason };
}

export type LaunchBriefNotice =
  | { kind: "resending"; reason: string }
  | { kind: "gave_up"; reason: string }
  | { kind: "unconfirmed" }
  | { kind: "fallback"; reason: string };

function noticeBody(notice: LaunchBriefNotice): string {
  switch (notice.kind) {
    case "resending":
      return `依頼文が届いていません (${notice.reason})。同じ依頼文を 1 回だけ再送します。`;
    case "gave_up":
      return `依頼文が届いた記録がありません (${notice.reason})。自動の再送はこれ以上しません。端末を確認し、必要なら送り直してください。`;
    case "unconfirmed":
      return "依頼文が届いたことを確認できません。二重実行を避けるため再送しません。端末かスレッドを確認してください。";
    case "fallback":
      return `依頼文を起動引数で渡せませんでした (${notice.reason})。打鍵経路で届くのを待ち、届かなければ再送します。`;
  }
}

/** 子のスレッドへの 1 行。 */
export function buildLaunchBriefThreadText(notice: LaunchBriefNotice): string {
  return `⚠ ${noticeBody(notice)}`;
}

/** 親セッションへの inject。 */
export function buildLaunchBriefParentText(childSessionId: string, notice: LaunchBriefNotice): string {
  return `【依頼文の配送】子セッション ${childSessionId}: ${noticeBody(notice)}`;
}
