/**
 * Lictor が記録した inject の不達 (`lictor.inject.unsubmitted`)・破棄 (`lictor.inject.dropped`)・
 * 起動直後の保留 (`lictor.inject.held_startup`) を、 そのセッションのスレッドへ短く知らせる文と連投抑止 (純関数)。
 *
 * - 本文 (inject した依頼文) は含めない。 文字数・source などの数値だけを載せる。
 * - 同じセッション・同じ種類は `LICTOR_INJECT_NOTICE_WINDOW_SEC` の間 1 回だけ知らせる。
 *   記録は session metadata `lictor_inject_notice` (種類 → 最後に知らせた時刻) に残す。
 *
 * @implements spec/feature/lictor-inject-notice.md
 */

export const LICTOR_INJECT_UNSUBMITTED_KIND = "lictor.inject.unsubmitted";
export const LICTOR_INJECT_HELD_STARTUP_KIND = "lictor.inject.held_startup";
export const LICTOR_INJECT_DROPPED_KIND = "lictor.inject.dropped";
export const LICTOR_INJECT_NOTICE_METADATA_KEY = "lictor_inject_notice";
/** 同じ種類の通知を抑える時間 (秒)。 */
export const LICTOR_INJECT_NOTICE_WINDOW_SEC = 10 * 60;

export type LictorInjectNoticeKind =
  | typeof LICTOR_INJECT_UNSUBMITTED_KIND
  | typeof LICTOR_INJECT_HELD_STARTUP_KIND
  | typeof LICTOR_INJECT_DROPPED_KIND;

export function isLictorInjectNoticeKind(kind: string): kind is LictorInjectNoticeKind {
  return kind === LICTOR_INJECT_UNSUBMITTED_KIND
    || kind === LICTOR_INJECT_HELD_STARTUP_KIND
    || kind === LICTOR_INJECT_DROPPED_KIND;
}

function num(value: unknown): number | null {
  return typeof value === "number" && Number.isFinite(value) && value >= 0 ? Math.floor(value) : null;
}

/** source・確認画面の種別は短い識別子だけを載せる (任意文字列をスレッドへ流さない)。 */
function label(value: unknown): string | null {
  if (typeof value !== "string") return null;
  const trimmed = value.trim();
  return /^[A-Za-z0-9._:@-]{1,64}$/.test(trimmed) ? trimmed : null;
}

function seconds(ms: number | null): string | null {
  return ms === null ? null : `${Math.round(ms / 1000)} 秒`;
}

/** スレッドへ投稿する 1〜2 行。 */
export function buildLictorInjectNoticeText(kind: LictorInjectNoticeKind, payload: Record<string, unknown>): string {
  if (kind === LICTOR_INJECT_UNSUBMITTED_KIND) {
    const details = [
      num(payload.chars) !== null ? `${num(payload.chars)} 文字` : null,
      label(payload.source) ? `source ${label(payload.source)}` : null,
      num(payload.forced_enter_count) !== null ? `Enter 再送 ${num(payload.forced_enter_count)} 回` : null,
      seconds(num(payload.waited_ms)) ? `${seconds(num(payload.waited_ms))}待機` : null,
    ].filter((item): item is string => item !== null);
    return [
      `⚠ 依頼の inject が送信されませんでした${details.length ? ` (${details.join(" / ")})` : ""}。`,
      "入力欄に文が残っている可能性があります。端末を確認し、必要なら送り直してください。",
    ].join("\n");
  }
  if (kind === LICTOR_INJECT_DROPPED_KIND) {
    const details = [
      num(payload.chars) !== null ? `${num(payload.chars)} 文字` : null,
      label(payload.source) ? `source ${label(payload.source)}` : null,
      label(payload.stage) ? `stage ${label(payload.stage)}` : null,
      label(payload.reason) ? `reason ${label(payload.reason)}` : null,
    ].filter((item): item is string => item !== null);
    return [
      `⚠ Lictor が inject を破棄しました${details.length ? ` (${details.join(" / ")})` : ""}。`,
      "届いていません。必要なら送り直してください。",
    ].join("\n");
  }
  const held = num(payload.held_count);
  const waited = seconds(num(payload.waited_ms));
  const dialog = label(payload.startup_dialog);
  return [
    `⏸ 起動直後のため依頼の inject を${held !== null ? ` ${held} 件` : ""}保留しています${waited ? ` (${waited}経過)` : ""}。`,
    dialog
      ? `起動時の確認画面 (${dialog}) が開いている可能性があります。端末で答えると保留分が送られます。`
      : "起動が終わると保留分が送られます。長く続くときは端末を確認してください。",
  ].join("\n");
}

function readNoticeTimes(metadata: Record<string, unknown>): Record<string, number> {
  const value = metadata[LICTOR_INJECT_NOTICE_METADATA_KEY];
  if (!value || typeof value !== "object" || Array.isArray(value)) return {};
  const out: Record<string, number> = {};
  for (const [key, at] of Object.entries(value as Record<string, unknown>)) {
    if (typeof at === "number" && Number.isFinite(at)) out[key] = at;
  }
  return out;
}

/**
 * 知らせるなら記録を更新した metadata を、 抑止期間内なら null を返す。
 * 呼び出し側は updateMetadata の中で使い、 記録を書けたときだけ投稿する (記録先行)。
 */
export function claimLictorInjectNotice(
  metadata: Record<string, unknown>,
  kind: LictorInjectNoticeKind,
  now: number,
  windowSec: number = LICTOR_INJECT_NOTICE_WINDOW_SEC,
): Record<string, unknown> | null {
  const times = readNoticeTimes(metadata);
  const last = times[kind];
  if (last !== undefined && now - last < windowSec) return null;
  return { ...metadata, [LICTOR_INJECT_NOTICE_METADATA_KEY]: { ...times, [kind]: now } };
}
