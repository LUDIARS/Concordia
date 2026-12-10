/**
 * 停止セッションの協働復帰 nudge.
 *
 * 方針:
 *   Concordia は単独 AI Agent をずっと走らせ続けるのではなく、止まっている作業へ
 *   状況の見直し・小さな再実装・worktree 分割/委譲を促す。人間の判断が必要なら
 *   ask で止める。
 *
 * 仕組み:
 *   - 周期 (既定 10 分) で全 active session を走査。
 *   - 各 session の **最後に会話が動いた時刻** を見る。 provider (Claude / Codex) を問わず、
 *     Lictor が transcript を tail して Concordia へ送った transcript frame の最終時刻
 *     (transcript_logs の MAX(ts)) を共通の正本とする (2026-10-24 neco 指示)。
 *     provider ごとのファイル mtime は書き込み方が違い進捗を正しく表さないため、
 *     frame が 1 件も届いていないセッションの後方互換にだけ使う。
 *     last_seen_at は WS ハートビート由来で「プロセス生存」 signal にすぎず、 idle を表さない。
 *   - idleSec (既定 600 = 巡回間隔と同じ 10 分) 以上無更新で、 かつ **人間判断待ちでない**
 *     セッションにだけ、 「状態を見直して小さく再実装 / 判断が要るなら ask で停止」 を
 *     `session.inject` で流し込む。
 *   - 一度 nudge したら cooldownSec (既定 idleSec と同じ) は再 nudge しない
 *     (per-session の in-memory タイムスタンプで抑止)。
 *   - **前回 nudge に反応が無ければ再確認しない** (2026-08-27 neco 指示)。
 *     cooldown が明けても、 前回 nudge 以降 transcript が 1 度も動いていない
 *     (= セッションが何も応答していない) 間は再 nudge を送らない。 反応できない
 *     セッションへ同じ確認を積み上げても transcript を汚すだけで復帰しないため。
 *     Cc 再起動で in-memory の nudge 記録が消えた場合は、 transcript 末尾が
 *     「未応答の自動確認」 のままかどうかで同じ抑止を効かせる。
 *   - nudge 配達は独立した永続記録で抑止する。AI活動または子/審査の進行で再評価する。
 *     真正の人間回答待ちは human-wait / 質問 / 対人確認の状態所有者で保護する。
 *   - **3 アウト** (2026-10-05 neco 指示): 人間の反応が無いまま連続 3 回確認したら、
 *     セッションが返答していても以後は送らず人間の入力を待つ (auto-confirm-strikes.ts)。
 *     2026-11-16 neco 指示: Cc が作業状態を確認できる (state が unknown 以外) 間は 3 アウトで
 *     止めず、残作業が無くなるまで確認を続ける。
 *     2026-11-16 neco 指示「不明でも確認してくれ」: state=unknown でも 3 アウトで止めない。
 *     3 アウトで止めるのは状態照会なしの構成と委託の定期進捗だけ。同じ unknown も繰り返し確認し、
 *     変化の無い回は下記のとおり確認だけ送って Discord へは報告しない。
 *   - **変化なしは報告しない** (2026-11-16 neco 指示): 観測された動きの指紋 (followup-progress.ts /
 *     session-activity.ts) が前回と同じ回は確認だけ送り、session.stall_nudged は出さない
 *     (このイベントは 2026-11-19 以降 Discord へは投稿されない。WS 購読者向け)。
 *     動きは追跡状態 (ほぼ unknown) ではなく、自動確認以降の人間の入力・最終活動時刻・HEAD/作業ツリー・
 *     PR/委託の状態・サイドチャンネル現況から見る。管制の停止判定と同じ記録・同じ基準を使う。
 *   - **人間のやることの報告** (2026-10-08 neco 指示): 巡回ごとに reportHumanTodos を呼び、
 *     内容が初出・変化したときだけメンション付きで報告する (human-todo-report.ts)。
 *
 * 意図的に人間判断を仰いで止まっているセッションは除外する — そこへ「続行しろ」 と
 * 被せると人間の判断停止を踏み潰すため。待ちの signal は 2 系統あり、 どちらでも除外する:
 *
 *   1. transcript 末尾の ask マーカー (Lictor relay の ```ask フェンス)。
 *   2. Cc の未回答質問カード (discord_pending_questions に answered_at IS NULL の行)。
 *      AskUserQuestion 由来のカードは transcript に ask フェンスを残さないため、
 *      1 だけでは「カードを出して回答を待っている」 セッションを拾えない。
 *
 * fire-and-forget: WS 未接続なら inject は silent drop。 status 変更は行わない。
 */

import type { Awaitable } from "../shared/awaitable.js";
import { open, stat } from "node:fs/promises";
import { renderSessionFollowup, type SessionFollowupSnapshot } from "./session-followup-state.js";
import type { WorkPhaseView } from "../work/session-work-phase.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { SessionRow } from "../shared/types.js";
import { eventBus } from "../events.js";
import { createChildLogger } from "../shared/logger.js";
import { isWaitingForHumanResponse } from "./human-response-confirmation.js";
import { claimNudgeDelivery,readNudgeProgress } from "./nudge-delivery.js";
import { recordNudgeSkip, type NudgeSkipReason } from "./nudge-skip-record.js";
import { readResidentMarker } from "../delegation/sidecar/lifecycle-policy.js";
import { isHumanWaitActive } from "./human-wait.js";
import {
  isAiWorkInProgress,
  isAutoConfirmStruckOut,
  recordAutoConfirmStrike,
  renderAiWorkContinuation,
  renderStrikeOutNotice,
} from "./auto-confirm-strikes.js";
import { selectSessionFollowupState } from "./session-followup-state.js";
import {
  followupActivityFingerprint,
  recordFollowupProgress,
} from "./followup-progress.js";
import { renderFollowupInvestigation } from "./followup-investigation.js";
import { computeFollowupProgressRate } from "./followup-progress-rate.js";
import type { ObservedGitActivity } from "./session-activity-observe.js";
import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import { progressScope } from "./periodic-progress-policy.js";
import { canRequestProgress, type ProgressLimits } from "./periodic-progress-request.js";
import { buildProgressReportGuidance } from "./periodic-progress-guidance.js";
import { startSupervisedInterval, type SupervisedIntervalHandle } from "../shared/loop-bulkhead.js";
import {
  isBlockedByPendingQuestion,
  type PendingQuestionProbe,
} from "./pending-question-blocker.js";

const log = createChildLogger("stall-nudge");

export const STALL_NUDGE_SOURCE = "auto:stall-nudge";

/**
 * nudge 本文の先頭マーカー。 transcript 末尾の「未応答の自動確認」 判定 (isUnansweredNudge)
 * が本文とペアで成立するため、 buildNudgeText とここの両方を同時に変えること。
 */
export const STALL_NUDGE_SENTINEL = "[自動確認]";

/** ask 判定で末尾から読む最大バイト数 (巨大 transcript を全読みしない)。 */
const TAIL_BYTES = 64 * 1024;

export interface StalledSessionNudgeOptions {
  /** Live delegation identity, not a stale session metadata marker. */
  activeDelegationRunId?: (session: SessionRow) => string | null | Promise<string | null>;
  progressLimits?: ProgressLimits;
  progressEnabled?: boolean;
  resolveWorkState?: (session: SessionRow) => Promise<SessionFollowupSnapshot>;
  repo: SessionsRepo;
  /** scan 周期 (ms)。 既定 10 分。 */
  intervalMs?: number;
  /** transcript 無更新がこの秒数を超えたら「停止」 とみなす。 既定 600 (10 分)。 */
  idleSec?: number;
  /** 一度 nudge したら次の nudge までこの秒数空ける。 既定 idleSec と同じ。 */
  cooldownSec?: number;
  /** OFF なら何もしない。 既定 ON。 */
  enabled?: boolean;
  /** 自動確認を送らないセッション (部署の auto_check が off、 departments.md §9.6)。 */
  isAutoCheckDisabled?: (session: SessionRow) => Awaitable<boolean>;
  /** epoch-ms を返す注入可能クロック (テスト用)。 既定 Date.now。 */
  now?: () => number;
  /**
   * Lictor が送った transcript frame の最終時刻 (epoch-ms) を返す。 全 provider 共通の
   * 「最後に会話が動いた時刻」。 null (frame 未着) のときだけ transcriptMtimeMs へ落ちる。
   */
  lastActivityMs?: (s: SessionRow) => number | null | Promise<number | null>;
  /** 後方互換: transcript の mtime(epoch-ms) を返す seam。 既定 fs。 */
  transcriptMtimeMs?: (s: SessionRow) => Promise<number | null>;
  /** transcript 末尾テキストを返す seam (テスト用)。 既定 fs。 */
  readTranscriptTail?: (s: SessionRow) => Promise<string | null>;
  /**
   * そのセッションに未回答の Cc 質問カードがあるか。 true なら人間の回答待ちとして
   * nudge しない。照会失敗時も安全側で除外する。未指定なら判定しない
   * (= この経路では除外しない)。
   */
  hasPendingQuestion?: PendingQuestionProbe;
  /**
   * 巡回ごとに「人間のやること」を照合して報告する (human-todo-report.ts)。
   * idle・3 アウト・人間待ちに関係なく毎周呼ぶ — 人間向け通知の要否は報告側が
   * 前回からの変化で決めるので、AI への確認を止めている間も人間への報告は続く。
   */
  reportHumanTodos?: (session: SessionRow) => void | Promise<void>;
  /** 作業ツリーの HEAD と未コミット変更 (動きの指紋に使う)。未指定・失敗なら null。 */
  observeGit?: (session: SessionRow) => Promise<ObservedGitActivity | null>;
  /** サイドチャンネル現況の最終報告時刻 (epoch-sec)。未指定なら null。 */
  sideReportedAt?: (session: SessionRow) => Promise<number | null>;
}

export interface StalledSessionNudgeHandle {
  stop: () => void;
  /** 1 周分の走査を即実行 (テスト・手動用)。 nudge した session id を返す。 */
  runOnce: () => Promise<string[]>;
}

/** session の transcript ファイルパスを解決する (sweeper.tryRecover と同じ規約)。 */
export async function resolveTranscriptPath(s: SessionRow): Promise<string | null> {
  // Only Lictor identifies provider logs. Missing reports must not trigger a host-wide scan.
  return s.transcript_path;
}

async function defaultMtimeMs(s: SessionRow): Promise<number | null> {
  const path = await resolveTranscriptPath(s);
  if (!path) return null;
  try {
    return (await stat(path)).mtimeMs;
  } catch {
    return null;
  }
}

/** transcript 末尾を読む既定実装。 run watchdog (delegation) も ask 判定に再利用する。 */
export async function readSessionTranscriptTail(s: SessionRow): Promise<string | null> {
  const path = await resolveTranscriptPath(s);
  if (!path) return null;
  try {
    const fh = await open(path, "r");
    try {
      const size = (await fh.stat()).size;
      const start = Math.max(0, size - TAIL_BYTES);
      const len = size - start;
      if (len <= 0) return "";
      const buf = Buffer.allocUnsafe(len);
      await fh.read(buf, 0, len, start);
      return buf.toString("utf8");
    } finally {
      await fh.close();
    }
  } catch {
    return null;
  }
}

/**
 * transcript 末尾から「最後のメッセージが ask マーカー (人間判断待ち) か」 を判定する純関数。
 *
 * - Claude Code / Lictor relay の ask プロトコルは ```ask フェンス付きコードブロック。
 * - 最後の assistant メッセージにそのフェンスがあり、 かつその後に user メッセージが
 *   無ければ「人間の回答待ち」 とみなす (回答済みなら user 行が後に来るため除外)。
 * - JSONL でなくとも (生テキスト fallback)、 末尾付近に ```ask があれば awaiting 扱い。
 *
 * 保守的: 判定不能なら false (= nudge 対象に含める)。 末尾の "?" だけでは awaiting に
 * しない (assistant の修辞疑問で誤検知するため)。 ask マーカーを唯一の強 signal とする。
 */
export function isAwaitingHumanInput(tail: string | null): boolean {
  if (!tail) return false;
  const lines = tail.split(/\r?\n/).filter((l) => l.trim());
  // JSONL として末尾から解釈を試みる。
  let sawAskInLastAssistant = false;
  let resolved = false;
  for (let i = lines.length - 1; i >= 0; i--) {
    let obj: unknown;
    try {
      obj = JSON.parse(lines[i]);
    } catch {
      continue; // JSON でない行はスキップ (末尾が途中で切れている場合など)
    }
    const o = asRecord(obj);
    if (!o) continue;
    const role = (o.role ?? o.type) as string | undefined;
    if (role === "user" || o.type === "tool_result") {
      // 直近の意味のあるイベントが user 入力 → 既に回答済み or 入力直後 → 待ちでない。
      resolved = true;
      break;
    }
    if (role === "assistant") {
      const text = extractAllText(o);
      if (text && hasAskMarker(text)) sawAskInLastAssistant = true;
      resolved = true;
      break;
    }
  }
  if (resolved) return sawAskInLastAssistant;
  // JSONL として解釈できない (生テキスト)。 末尾に ask フェンスがあれば awaiting。
  return hasAskMarker(tail);
}

/** ```ask フェンス (情報文字列 ask) を含むか。 */
function hasAskMarker(text: string): boolean {
  return /(^|\n)\s*```ask\b/.test(text);
}

/**
 * transcript 末尾が「未応答の自動確認」 (= 前回の nudge が届いたままセッションが何も
 * 返していない) かを判定する純関数。 true なら再確認を送らない。
 *
 * - 末尾から見て最初の意味のあるイベントが、 STALL_NUDGE_SENTINEL で始まる user
 *   メッセージ (= inject された nudge 本文) なら未応答。
 * - assistant / tool_result が後に来ていれば、 セッションは nudge 後に動いている
 *   (= 反応あり) ので false。
 * - sentinel を含まない user メッセージは人間の実入力なので false。
 * - 判定不能 (JSONL でない・空) は false (= 従来どおり nudge 候補に残す)。
 *
 * in-memory の lastNudge 記録は Cc 再起動で消えるため、 この transcript ベースの
 * 判定が再起動をまたいだ「無反応なら再確認しない」 の保険になる。
 */
export function isUnansweredNudge(tail: string | null): boolean {
  if (!tail) return false;
  const lines = tail.split(/\r?\n/).filter((l) => l.trim());
  for (let i = lines.length - 1; i >= 0; i--) {
    let obj: unknown;
    try {
      obj = JSON.parse(lines[i]);
    } catch {
      continue; // JSON でない行はスキップ (末尾が途中で切れている場合など)
    }
    const o = asRecord(obj);
    if (!o) continue;
    const role = transcriptEventRole(o);
    if (role === "assistant" || role === "tool_result") return false;
    if (role === "user") {
      const text = extractAllText(o);
      return text.trimStart().startsWith(STALL_NUDGE_SENTINEL);
    }
  }
  return false;
}

/** Claude / Codex の JSONL envelope 差を吸収して会話上の role を返す。 */
function transcriptEventRole(event: Record<string, unknown>): string | undefined {
  const payload = asRecord(event.payload);
  const message = asRecord(event.message) ?? asRecord(payload?.message);
  const role = event.role ?? payload?.role ?? message?.role;
  if (typeof role === "string") return role;

  const type = event.type;
  if (type === "user" || type === "assistant" || type === "tool_result") return type;
  if (type === "response_item") {
    return payload?.type === "function_call_output" ? "tool_result" : "assistant";
  }
  return undefined;
}

function extractAllText(msg: Record<string, unknown>): string {
  const payload = asRecord(msg.payload);
  const message = asRecord(msg.message) ?? asRecord(payload?.message);
  const content = msg.content ?? message?.content ?? payload?.content ?? payload?.text;
  if (typeof content === "string") return content;
  if (Array.isArray(content)) {
    const parts: string[] = [];
    for (const part of content) {
      if (typeof part === "string") parts.push(part);
      else if (part && typeof part === "object" && typeof (part as { text?: unknown }).text === "string") {
        parts.push((part as { text: string }).text);
      }
    }
    return parts.join("\n");
  }
  return "";
}

function asRecord(value: unknown): Record<string, unknown> | undefined {
  return value && typeof value === "object" && !Array.isArray(value)
    ? (value as Record<string, unknown>)
    : undefined;
}

/** 外部状態が取得できない場合も unknown を明示し、実行・終了許可を推測しない。 */
export function buildNudgeText(_provider: string, snapshot?: SessionFollowupSnapshot, _phase?: WorkPhaseView): string {
  return renderSessionFollowup(snapshot);
}

/**
 * nudge すべきかの純判定。
 * - idle 閾値未満なら false。
 * - 人間判断待ち (awaiting) なら false。
 * - 直近 nudge から cooldown 未満なら false。
 * - 直近 nudge 以降 会話が動いていない (= 前回の確認に反応が無い) なら false。
 *   会話が動いた場合だけ候補に残す。人間応答の永続 gate は送信直前に別途確認する。
 */
export function shouldNudge(args: {
  idleMs: number;
  idleThresholdMs: number;
  awaiting: boolean;
  lastNudgeMs: number | null;
  cooldownMs: number;
  nowMs: number;
  /** 最後に会話が動いた時刻 (epoch-ms)。 null なら無反応判定を行わない。 */
  lastActivityMs?: number | null;
}): boolean {
  if (args.idleMs < args.idleThresholdMs) return false;
  if (args.awaiting) return false;
  if (args.lastNudgeMs != null && args.nowMs - args.lastNudgeMs < args.cooldownMs) return false;
  if (
    args.lastNudgeMs != null &&
    args.lastActivityMs != null &&
    args.lastActivityMs <= args.lastNudgeMs
  ) return false;
  return true;
}

async function safeSideReportedAt(opts: StalledSessionNudgeOptions, session: SessionRow): Promise<number | null> {
  try {
    return (await opts.sideReportedAt?.(session)) ?? null;
  } catch {
    return null;
  }
}

export function startStalledSessionNudge(
  opts: StalledSessionNudgeOptions,
): StalledSessionNudgeHandle {
  const intervalMs = opts.intervalMs ?? 10 * 60 * 1000;
  const idleSec = opts.idleSec ?? 600;
  const cooldownSec = opts.cooldownSec ?? idleSec;
  const enabled = opts.enabled ?? true;
  const now = opts.now ?? Date.now;
  const mtimeOf = opts.transcriptMtimeMs ?? defaultMtimeMs;
  // Lictor frames are the provider-neutral progress signal; file mtime is legacy fallback only.
  const activityOf = async (s: SessionRow): Promise<number | null> =>
    (await opts.lastActivityMs?.(s)) ?? (await mtimeOf(s));
  const readTail = opts.readTranscriptTail ?? readSessionTranscriptTail;
  const idleThresholdMs = idleSec * 1000;
  const cooldownMs = cooldownSec * 1000;
  /** per-session の最終 nudge 時刻 (epoch-ms)。 */
  const lastNudge = new Map<string, number>();
  let supervised: SupervisedIntervalHandle | null = null;

  async function runOnce(): Promise<string[]> {
    if (!enabled) return [];
    const nowMs = now();
    const active = await opts.repo.findAllActive();
    const activeIds = new Set(active.map((s) => s.id));
    // 消えた session の cooldown 記録を掃除。
    for (const id of lastNudge.keys()) {
      if (!activeIds.has(id)) lastNudge.delete(id);
    }

    const nudged: string[] = [];
    const skip = (sessionId: string, reason: NudgeSkipReason) => recordNudgeSkip(opts.repo, log, sessionId, reason, nowMs);
    for (const s of active) {
      const scope = progressScope(s.metadata, (await opts.activeDelegationRunId?.(s)) ?? null);
      if (readResidentMarker(s.metadata) && !scope) continue; // Busy residents are tracked by their live run.
      if (await opts.isAutoCheckDisabled?.(s)) continue;
      try {
        await opts.reportHumanTodos?.(s);
      } catch (e) {
        // 報告の失敗で AI への自動確認や他セッションの巡回を止めない。
        log.warn({ session_id: s.id, err: (e as Error).message }, "human todo report failed");
      }
      // 状態照会が無い構成と委託の定期進捗は従来どおり 3 アウトで止め、外部照会も避ける。
      // 状態照会がある構成は state (unknown を含む) を問わず 3 アウトで止めない。
      const struckOut = isAutoConfirmStruckOut(s.metadata);
      if (struckOut && (scope || !opts.resolveWorkState)) continue;
      if (scope && opts.progressEnabled === false) continue;
      if (scope && !canRequestProgress(s.metadata, nowMs, intervalMs,
        opts.progressLimits ?? { maxContinuations: 6, maxRuntimeSec: 7200 })) continue;
      const activityMs = await activityOf(s);
      if (activityMs == null) continue; // 活動時刻不明 (idle 計測不能) はスキップ。
      const progressMs = readNudgeProgress(s.metadata);
      if (progressMs > (lastNudge.get(s.id) ?? 0)) lastNudge.delete(s.id);
      const idleMs = nowMs - activityMs;
      // 安い判定 (idle / cooldown) を先に。 awaiting は transcript 読みが要るので候補だけ評価。
      if (
        !shouldNudge({
          idleMs,
          idleThresholdMs: scope ? 0 : idleThresholdMs,
          awaiting: false,
          lastNudgeMs: lastNudge.get(s.id) ?? null,
          cooldownMs: scope ? intervalMs : cooldownMs,
          nowMs,
          lastActivityMs: activityMs,
        })
      ) {
        continue;
      }
      // Cc の質問カード待ちは DB 1 本で判る。 transcript 末尾読みより安いので先に見る。
      if (await isBlockedByPendingQuestion(opts.hasPendingQuestion, s.id) || await isHumanWaitActive(opts.repo, s.id)) {
        await skip(s.id, "pending_question_or_human_wait");
        continue;
      }
      const tail = await readTail(s);
      if (isAwaitingHumanInput(tail)) {
        await skip(s.id, "awaiting_human_input_ask");
        continue;
      }
      // 前回の自動確認が transcript 末尾に未応答のまま残っている = 反応が無い。
      // in-memory の lastNudge が消えていて (Cc 再起動後など) 活動時刻ゲートを
      // 素通りした場合も、 ここで再確認を止める。
      if (isUnansweredNudge(tail) && progressMs <= activityMs) {
        await skip(s.id, "previous_nudge_unanswered");
        continue;
      }
      // Progress is assessed by the assigned agent; no external state scan is needed for a report request.
      const workState = scope ? undefined : await opts.resolveWorkState?.(s).catch(() => undefined);
      const followupState = workState ? selectSessionFollowupState(workState) : "unknown";
      const aiWork = !!workState && isAiWorkInProgress(followupState);
      // 状態照会がある構成では unknown を含むどの状態でも 3 アウトで止めない (2026-11-16 neco 指示)。
      const strikeExempt = !scope && !!opts.resolveWorkState;
      if (struckOut && !strikeExempt) { await skip(s.id, "struck_out"); continue; }
      // The registry request may outlive the user's transition to a question card.
      if (await isBlockedByPendingQuestion(opts.hasPendingQuestion, s.id) || await isHumanWaitActive(opts.repo, s.id)) {
        await skip(s.id, "pending_question_or_human_wait");
        continue;
      }
      // 委託 run は DB の口から読む (await)。 セッションの読み直しより前に済ませ、
      // 読み直しから inject までの間に await を挟まない。
      const latestRunId = scope ? (await opts.activeDelegationRunId?.(s)) ?? null : null;
      const latest = await opts.repo.findSession(s.id);
      if (!latest || latest.status !== "active") continue;
      if (latest.repo_path !== s.repo_path || latest.repo_origin !== s.repo_origin
        || latest.branch !== s.branch || latest.target_project !== s.target_project
        || readSubsidiaryId(latest.metadata) !== readSubsidiaryId(s.metadata)
        || latest.current_task !== s.current_task) { await skip(s.id, "session_changed"); continue; }
      if (await isWaitingForHumanResponse(opts.repo,s.id)) { await skip(s.id, "awaiting_human_response"); continue; }
      if (!strikeExempt && isAutoConfirmStruckOut(latest.metadata)) { await skip(s.id, "struck_out"); continue; }
      if (scope && (progressScope(latest.metadata, latestRunId) !== scope
        || !canRequestProgress(latest.metadata, nowMs, intervalMs,
          opts.progressLimits ?? { maxContinuations: 6, maxRuntimeSec: 7200 }))) continue;
      const text = scope ? buildProgressReportGuidance() : buildNudgeText(s.provider, workState);
      const injection = { type: "session.inject" as const, target_session_id: s.id,
        text, source: STALL_NUDGE_SOURCE, ts: Math.floor(nowMs / 1000) };
      if (!await eventBus.canDeliverInject(injection)) { await skip(s.id, "undeliverable"); continue; }
      if (!await claimNudgeDelivery(opts.repo,s.id,activityMs,nowMs, scope ? intervalMs : 0)) { await skip(s.id, "delivery_claim_lost"); continue; }
      lastNudge.set(s.id, nowMs);
      const strikes = await recordAutoConfirmStrike(opts.repo, s.id);
      // 観測された動きが前回と同じかを記録する。状態照会が無い構成・委託の定期進捗は比べない。
      const progress = !scope && opts.resolveWorkState
        ? await recordFollowupProgress(opts.repo, s.id, followupActivityFingerprint({
          tail, lastActivityMs: activityMs, nudgeSentinel: STALL_NUDGE_SENTINEL,
          git: await opts.observeGit?.(s).catch(() => null) ?? null,
          snapshot: workState,
          sideReportedAt: await safeSideReportedAt(opts, s),
        }), nowMs, followupState)
        : null;
      const unchanged = progress !== null && !progress.changed;
      const closing = [
        ...(aiWork ? renderAiWorkContinuation() : []),
        // FU-INVESTIGATE: 進捗率も動きも前回と同じなら「[変化なし]」ではなく原因調査モードへ入れる。
        ...(unchanged ? renderFollowupInvestigation(computeFollowupProgressRate(workState), progress.unchangedCount) : []),
        // 3 アウトで止まらない状態には停止予告を出さない (実際には止まらないため)。
        ...(strikeExempt ? [] : renderStrikeOutNotice(strikes)),
      ];
      eventBus.emit({
        type: "session.inject",
        target_session_id: s.id,
        // Read the local phase even when external review state is unavailable;
        // the guidance then requests an assessment without assuming review is idle.
        text: [text, ...closing].join("\n"),
        source: STALL_NUDGE_SOURCE,
        ts: Math.floor(nowMs / 1000),
      });
      // Discord へ「自動確認を送った」事実だけを通知する (本文や個人識別子は載せない)。
      // 作業状態が前回と同じ回は通知しない (確認自体は上で送っている)。
      if (unchanged) {
        log.info(
          { session_id: s.id, state: followupState, unchanged_count: progress.unchangedCount },
          "stall nudge report skipped: no observed activity since previous check",
        );
      }
      if (!scope && !unchanged) eventBus.emit({
        type: "session.stall_nudged",
        target_session_id: s.id,
        idle_sec: Math.round(idleMs / 1000),
        ts: Math.floor(nowMs / 1000),
      });
      nudged.push(s.id);
      log.info(
        { session_id: s.id, idle_sec: Math.round(idleMs / 1000), state: followupState, unchanged },
        "stalled session nudged to continue",
      );
    }
    return nudged;
  }

  if (enabled) {
    supervised = startSupervisedInterval("stalled-session-nudge", runOnce, {
      intervalMs,
      log: { warn: (message) => log.warn(message) },
    });
    log.info({ intervalMs, idleSec, cooldownSec }, "stalled-session nudge started");
  } else {
    log.info("stalled-session nudge disabled");
  }

  return {
    stop: () => {
      supervised?.stop();
      supervised = null;
    },
    runOnce,
  };
}
