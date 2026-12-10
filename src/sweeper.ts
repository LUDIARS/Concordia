/**
 * Background sweeper.
 *
 * - active で last_seen_at が古い → status=lost + lost event 追加 + recovery を試みる
 * - lost で last_seen_at が更に古い → status=abandoned
 * - 古い session_events を auto-purge
 */

import { open } from "node:fs/promises";
import type { DbQueryable } from "./db/port/types.js";
import type { SessionsRepo } from "./db/sessions-repo.js";
import { archiveAndPurgeOlderThan, type ArchiveTableSpec } from "./db/log-archive.js";
import type { TasksRepo } from "./db/tasks-repo.js";
import type { RulesRepo } from "./db/rules-repo.js";
import type { StatsRepo } from "./db/stats-repo.js";
import type { TranscriptLogsRepo } from "./db/transcript-logs-repo.js";
import type { SessionMessagesRepo } from "./db/session-messages-repo.js";
import { getProvider } from "./providers/index.js";
import { createChildLogger } from "./shared/logger.js";
import { eventBus } from "./events.js";
import { createLoopBulkhead } from "./shared/loop-bulkhead.js";
import { isSessionEndPending, SESSION_END_PENDING_AT_KEY } from "./control/session-end-process.js";

const log = createChildLogger("sweeper");
/** API で動かす相談 (provider=consult-api) を lost にするまでの静止時間 (秒)。 */
export const CONSULT_API_IDLE_LOST_SEC = 24 * 60 * 60;

export interface SweeperOptions {
  repo: SessionsRepo;
  tasks: TasksRepo;
  transcriptLogs: Pick<TranscriptLogsRepo, "purgeOlderThan" | "flush">;
  sessionMessages: Pick<SessionMessagesRepo, "purgeOlderThan">;
  rules: Pick<RulesRepo, "purgeLogsOlderThan">;
  stats: Pick<StatsRepo, "purgeOlderThan">;
  intervalMs: number;
  lostAfterSec: number;
  abandonedAfterSec: number;
  /** lost/abandoned 状態で last_seen_at がこの秒数以上古い session を DELETE する閾値. default 30 分. */
  lostPurgeAfterSec: number;
  purgeAfterDays: number;
  transcriptRetentionDays: number;
  rulesLogRetentionDays: number;
  sessionStatsRetentionDays: number;
  /** ログ退避に使う DB ハンドル。 未指定なら退避せず、 従来どおり repo の DELETE で刈る。 */
  db?: DbQueryable;
  /** 刈った行を残す zip の出力先。 `db` と対で指定する。 */
  logArchiveDir?: string;
  /**
   * Cc 停止中に transcript へ残されたエスカレーション宣言を取り込む口
   * (spec/feature/escalation-mode.md §1)。 未注入なら何もしない。
   * sweeper は「復帰後に必ず回る周期」 なので、 取り込みの契機をここに借りる。
   */
  ingestEscalationRecords?: () => void | Promise<void>;
  /**
   * 外部エージェント宛て指令の掃除 (spec/feature/agent-instructions-bridge.md)。 30 分 result の無い acked を
   * pending に戻し、 90 日を過ぎた done / failed を消す。 未注入なら何もしない。
   */
  sweepAgentInstructions?: () => void;
  /** 現在時刻の注入口。夜間窓判定のテスト用。既定 `() => new Date()`。 */
  nowDate?: () => Date;
  /**
   * 保存期間を過ぎた本文・ID・退避ファイルを消す (spec/data/log-retention.md §2)。 毎周期呼び、 夜間窓に
   * 入っているかを渡す。 走らせるかは受け手が決める (夜に 1 回、 24 時間を超えて止まっていたら窓の外でも)。
   * 未注入なら何もしない。
   */
  runRetentionSweep?: (input: { inNightWindow: boolean }) => Promise<void>;
  /**
   * KVS の presence (spec/feature/kvs-signals.md の SPEC-CC-KVS-PRESENCE)。 KVS を使うと DB の last_seen_at は 60 秒に
   * 1 回へ間引くので、 lost にする前に KVS の最後に見た時刻を確かめる。 未注入・KVS が無いときは DB だけで判定する。
   */
  presence?: { lastSeen(sessionId: string): Promise<number | null> };
}

/**
 * ログ退避 (zip + DELETE) を許す夜間窓 (JST)。01:00–02:59。
 * 03:00 の nightly 点検 (src/db/nightly-vacuum.ts) の直前に刈り終える。空きページは
 * 以後の書き込みで再利用される (2026-11-22 から本体では VACUUM しない、FS-36)。日中は刈らない — zip の同期 deflate と
 * DELETE がイベントループを止め、Discord の応答期限 (3 秒) を壊すため
 * (2026-08-25 実害、neco 指示「DELETE は夜のバキュームまで遅延」)。
 */
export const LOG_PURGE_WINDOW = { startHour: 1, endHour: 3 } as const;
const LOG_PURGE_TIME_ZONE = "Asia/Tokyo";
const logPurgeHourFormatter = new Intl.DateTimeFormat("en-GB", {
  timeZone: LOG_PURGE_TIME_ZONE,
  hour: "2-digit",
  hourCycle: "h23",
});

/** 純関数: `date` が JST の夜間ログ退避窓に入っているか。 */
export function isWithinLogPurgeWindow(
  date: Date,
  window: { startHour: number; endHour: number } = LOG_PURGE_WINDOW,
): boolean {
  const hour = Number(logPurgeHourFormatter.format(date));
  return hour >= window.startHour && hour < window.endHour;
}

/**
 * 退避対象。 テーブル名と時刻列を SQL へ埋めるため、 ここに書いた固定値だけを使う。
 * 退避の順序は行数の多い順 (1 周期の上限に当たっても、 効く順に減らす)。
 *
 * `flushPending` は、 退避の前に書き切っておく必要があるバッファを持つテーブルだけ
 * 指定する。 テーブル名の文字列比較で分岐すると、 対象が増えたときに書き忘れる。
 */
const ARCHIVED_LOG_TABLES: ReadonlyArray<{
  spec: ArchiveTableSpec;
  retention: (opts: SweeperOptions) => number;
  flushPending?: (opts: SweeperOptions) => Promise<void>;
}> = [
  {
    spec: { table: "transcript_logs", tsExpression: "ts" },
    retention: (o) => o.transcriptRetentionDays,
    // insert() は setImmediate 待ちのキューを持つ。 退避対象から漏らさない。
    flushPending: (o) => o.transcriptLogs.flush(),
  },
  {
    spec: { table: "session_messages", tsExpression: "COALESCE(edited_ts, ts)" },
    retention: (o) => o.transcriptRetentionDays,
  },
  { spec: { table: "rules_log", tsExpression: "ts" }, retention: (o) => o.rulesLogRetentionDays },
  { spec: { table: "session_stats", tsExpression: "ts" }, retention: (o) => o.sessionStatsRetentionDays },
];

export function startSweeper(opts: SweeperOptions): { stop: () => void; runOnce: () => Promise<void> } {
  let timer: NodeJS.Timeout | null = null;
  const bulkhead = createLoopBulkhead("sweeper", {
    log: { warn: (message) => log.warn(message) },
    onHalt: () => {
      if (timer) clearInterval(timer);
      timer = null;
    },
  });

  async function tick(): Promise<void> {
    await bulkhead.run(runOnce);
  }

  const nowDate = opts.nowDate ?? (() => new Date());

  /**
   * 保持期間を過ぎたログ行を刈る。 退避先が構成されていれば zip へ残してから消し、
   * されていなければ従来どおり DELETE だけを行う (退避の失敗で刈り込みを止めない)。
   */
  async function purgeLogTables(now: number): Promise<void> {
    const archiveDir = opts.logArchiveDir;
    const db = opts.db;
    if (db && archiveDir) {
      for (const target of ARCHIVED_LOG_TABLES) {
        const cutoff = now - target.retention(opts) * 86400;
        try {
          await target.flushPending?.(opts);
          const result = await archiveAndPurgeOlderThan(db, target.spec, cutoff, { archiveDir });
          if (result.purged > 0) {
            log.info(
              {
                table: target.spec.table,
                purged: result.purged,
                archive: result.archivePath,
                truncated: result.truncated,
              },
              "old log rows archived and purged",
            );
          }
        } catch (error) {
          // 退避に失敗した周期は「刈らない」を選ぶ。 zip を残せないまま消すより溜める方が戻せる。
          log.warn(
            { table: target.spec.table, err: (error as Error).message },
            "log archive failed; rows were kept for the next sweep",
          );
        }
      }
      return;
    }

    const transcriptPurged = await opts.transcriptLogs.purgeOlderThan(
      now - opts.transcriptRetentionDays * 86400,
    );
    const sessionMessagesPurged = await opts.sessionMessages.purgeOlderThan(
      now - opts.transcriptRetentionDays * 86400,
    );
    const rulesPurged = await opts.rules.purgeLogsOlderThan(now - opts.rulesLogRetentionDays * 86400);
    const statsPurged = await opts.stats.purgeOlderThan(now - opts.sessionStatsRetentionDays * 86400);
    if (transcriptPurged + sessionMessagesPurged + rulesPurged + statsPurged > 0) {
      log.info(
        { transcriptPurged, sessionMessagesPurged, rulesPurged, statsPurged },
        "old transcript, session message, rule, and session stat rows purged",
      );
    }
  }

  async function runOnce(): Promise<void> {
    const now = Math.floor(Date.now() / 1000);

    // 0. Cc 停止中の transcript 宣言を監査記録へ取り込む。 他の刈り込みより先に走らせて、
    //    「エスカレーション中」 の状態が復帰直後の判断に間に合うようにする。
    if (opts.ingestEscalationRecords) {
      try {
        await opts.ingestEscalationRecords();
      } catch (error) {
        // 取り込みの失敗で sweeper 本体 (lost 判定・刈り込み) を止めない。
        log.warn({ err: (error as Error).message }, "escalation transcript intake failed");
      }
    }

    // 0.5 外部エージェント宛て指令: acked のまま 30 分 → pending へ戻す / 終端 90 日 → 削除。
    if (opts.sweepAgentInstructions) {
      try {
        opts.sweepAgentInstructions();
      } catch (error) {
        log.warn({ err: (error as Error).message }, "agent instruction sweep failed");
      }
    }

    // 0.7 API で動かす相談の初回指示の全文を、 transcript と同じ保存期間で消す。
    try {
      await opts.repo.clearConsultApiStartupTask(now - opts.transcriptRetentionDays * 86400);
    } catch (error) {
      log.warn({ err: (error as Error).message }, "consult-api startup task cleanup failed");
    }

    // 1. active → lost
    const lostCutoff = now - opts.lostAfterSec;
    // API で動かす相談は発言を待つ間に接続も heartbeat も無いので、 静止が 1 日続いたときだけ lost にする。
    for (const s of await opts.repo.findStaleActive(lostCutoff, Math.min(lostCutoff, now - CONSULT_API_IDLE_LOST_SEC))) {
      // KVS の presence が判定の時刻より後なら、 まだ生きている (DB への書き込みを間引いた分)。 DB を書き直して飛ばす。
      const seen = opts.presence ? await opts.presence.lastSeen(s.id) : null;
      if (seen !== null && seen > lostCutoff && seen > s.last_seen_at) {
        await opts.repo.writeLastSeen(s.id, seen);
        continue;
      }
      await opts.repo.setStatus(s.id, "lost", now);
      await opts.repo.appendEvent({
        session_id: s.id,
        ts: now,
        kind: "lost",
        payload: { last_seen_at: s.last_seen_at },
      });
      const recovered = await tryRecover(s.provider, s.transcript_path);
      if (recovered) {
        await opts.repo.appendEvent({
          session_id: s.id,
          ts: now,
          kind: "recovered",
          payload: recovered,
        });
      }
      // 他 active session に「離脱しました」通知
      eventBus.emit({ type: "session.lost", session_id: s.id, ts: now });
      log.info(
        { session_id: s.id, last_seen_at: s.last_seen_at, recovered: !!recovered },
        "session marked lost",
      );
    }

    // session-end 完了通知が来なかった ended session は、traffic / WS 切断後に lost へ移す。
    // Lictor の停止は時間ベースの ended 回収ではなく、lost 専用 reaper に委ねる。
    for (const candidate of await opts.repo.findStaleEndedWithMetadataKey(lostCutoff, SESSION_END_PENDING_AT_KEY)) {
      const current = await opts.repo.findSession(candidate.id);
      if (!current || current.status !== "ended" || current.ws_clients > 0 || !isSessionEndPending(current.metadata)) continue;
      await opts.repo.setStatus(current.id, "lost", now);
      await opts.repo.appendEvent({
        session_id: current.id,
        ts: now,
        kind: "lost",
        payload: { last_seen_at: current.last_seen_at, reason: "session-end completion not received" },
      });
      eventBus.emit({ type: "session.lost", session_id: current.id, ts: now });
      log.info({ session_id: current.id, last_seen_at: current.last_seen_at }, "incomplete session-end marked lost");
    }

    // 2. lost → abandoned
    const abandonedCutoff = now - opts.abandonedAfterSec;
    const abandonedCount = await opts.repo.abandonLost(abandonedCutoff);
    if (abandonedCount > 0) {
      log.info({ count: abandonedCount }, "lost sessions abandoned");
    }

    // 2.5 lost/abandoned で 30 分経過 → 完全削除 (UI を綺麗に保つため)
    const stalePurgeCutoff = now - opts.lostPurgeAfterSec;
    const purgedSessions = await opts.repo.purgeStale(stalePurgeCutoff);
    if (purgedSessions > 0) {
      log.info({ count: purgedSessions }, "lost/abandoned sessions purged");
    }

    // 3. event purge
    const eventPurgeCutoff = now - opts.purgeAfterDays * 86400;
    const purged = await opts.repo.purgeEventsOlderThan(eventPurgeCutoff);
    if (purged > 0) {
      log.info({ purged }, "old events purged");
    }

    // ログ退避 (zip 化 + DELETE) は夜間窓に限定する。日中に毎周期回すと、zip の
    // 同期 deflate と chunked DELETE がイベントループを 10〜21 秒止め、Discord の
    // interaction ack (3 秒期限) が全滅した (2026-08-25 実害。停止は毎分の
    // log-archive/*.zip 生成と runtime.event_loop.stall で観測)。夜間 03:00 の
    // nightly 点検 (src/db/nightly-vacuum.ts) の直前窓で刈る。空きページは再利用され、
    // 本体では VACUUM しない (2026-11-22、FS-36)。
    const inNightWindow = isWithinLogPurgeWindow(nowDate());
    if (inNightWindow) await purgeLogTables(now);
    if (opts.runRetentionSweep) {
      try {
        await opts.runRetentionSweep({ inNightWindow });
      } catch (error) {
        // 保存期間の掃除の失敗で lost 判定・タスク掃除を止めない。 次の周期で受け手が再判定する。
        log.warn({ err: (error as Error).message }, "retention sweep failed");
      }
    }

    // 4. expired pending_tasks を purge
    const expired = await opts.tasks.purgeExpired(now);
    if (expired > 0) {
      log.info({ expired }, "expired tasks purged");
    }

    // 5. 配信済だが応答が無い pending_tasks を retry 対象として delivered_at=NULL に戻す.
    //    既定: 5 分応答なしで再送、 最大 3 回まで.
    //    対象 kind は stat-collect だけに絞る (chat 系は応答性 ambiguous なので touch しない).
    const requeued = await opts.tasks.requeueForRetry({ kinds: ["stat-collect"], now });
    if (requeued.length > 0) {
      log.info({ count: requeued.length, kind: "stat-collect" }, "tasks requeued for retry");
    }
  }

  timer = setInterval(() => void tick(), opts.intervalMs);
  log.info({ intervalMs: opts.intervalMs }, "sweeper started");

  return {
    stop: () => {
      if (timer) clearInterval(timer);
      timer = null;
    },
    runOnce,
  };
}

/**
 * recovery 用に transcript を読む上限バイト数。 parseTranscript は末尾から走査する
 * ため末尾チャンクで足りる (巨大 transcript の全量読みは 2026-07-16 障害の主因)。
 * 上限以下のファイルは全量 = 旧実装と同一結果。 超える場合のみ末尾のみ読み、
 * jsonl_lines が下限値になる (recovery 情報としては許容)。
 */
const RECOVERY_READ_CAP_BYTES = 4 * 1024 * 1024;

async function tryRecover(
  provider: string,
  transcriptPath: string | null,
): Promise<unknown | null> {
  const p = getProvider(provider);
  if (!p) return null;
  // Discovery belongs to Lictor; wrapper ids are not provider session ids.
  const path = transcriptPath;
  if (!path) return null;
  try {
    const content = await readTailCapped(path, RECOVERY_READ_CAP_BYTES);
    if (content === null) return null;
    return await p.parseTranscript(content);
  } catch (err) {
    log.warn({ err: (err as Error).message, path }, "recovery failed");
    return null;
  }
}

/** 末尾 maxBytes までを読む (それ以下なら全量)。 読めなければ null。 */
async function readTailCapped(path: string, maxBytes: number): Promise<string | null> {
  let fh;
  try {
    fh = await open(path, "r");
  } catch {
    return null; // 旧 existsSync ガード相当 (無ければ黙って null)。
  }
  try {
    const size = (await fh.stat()).size;
    const start = Math.max(0, size - maxBytes);
    const buf = Buffer.allocUnsafe(size - start);
    const { bytesRead } = await fh.read(buf, 0, buf.length, start);
    let text = buf.toString("utf8", 0, bytesRead);
    if (start > 0) {
      // 途中から読んだ先頭の欠け行を捨てる (行境界に揃える)。
      const nl = text.indexOf("\n");
      text = nl >= 0 ? text.slice(nl + 1) : "";
    }
    return text;
  } finally {
    await fh.close();
  }
}
