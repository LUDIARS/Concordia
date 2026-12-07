/**
 * Concordia runtime config (env loader).
 *
 * 変数群は env-cli を介さず .env 直 load + process.env で読む.
 * Production は systemd 等で env を渡す前提.
 */

import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";

import {
  dedupeWorkspaceRoots,
  readExtraWorkspaceRoots,
} from "../config/workspace-roots.js";

// ワークスペースルートの dedupe は config レイヤーが正本。 既存の import 元
// (shared/config) を壊さないよう re-export だけ残す。
export { dedupeWorkspaceRoots };

/**
 * LUDIARS ワークスペースルート (= ローカルクローンの親ディレクトリ) の解決。
 *
 * 正本は Excubitor が spawn 時にプロセス env として注入する `LUDIARS_ROOT`
 * (Excubitor 側 `arsRoot()` = env `EXCUBITOR_ARS_ROOT` / `LUDIARS_ROOT` → cwd 親 で解決した値)。
 * 旧実装は `E:\Document\Ars` を直書きして「存在すれば採用」 していたが、 別ドライブ
 * (D:\LUDIARS) のマシンで全パスが壊れるため、 ドライブの焼き込みを廃止し注入 env を基準にする。
 * `.env` ファイルには依存しない (プロセス env のみ)。
 *
 * 未注入 (env 無し) なら空文字列を返す (= フォールバック無し)。 実行時は AdminState の上書き、
 * あるいは明示 env CONCORDIA_SPAWN_DEFAULT_CWD / CONCORDIA_WORKSPACE_ROOT が効く。
 */
function resolveLudiarsRoot(env: NodeJS.ProcessEnv): string {
  return (env.LUDIARS_ROOT ?? "").trim();
}

/**
 * テスト等から existsSync を差し替えるための注入インタフェース。
 * 省略時は `existsSync` が使われる。
 */
export interface ConfigProbe {
  exists?: (path: string) => boolean;
}

export interface ConcordiaConfig {
  host: string;
  port: number;
  dbPath: string;
  lostAfterSec: number;
  abandonedAfterSec: number;
  lostPurgeAfterSec: number;
  purgeAfterDays: number;
  sweeperIntervalMs: number;
  /** 孤児プロセス回収 (reaper) の有効/無効。 env `CONCORDIA_REAPER_ENABLED` (既定 ON)。 */
  reaperEnabled: boolean;
  /** reaper の走査間隔 (ms)。 env `CONCORDIA_REAPER_INTERVAL_MS` (既定 5 分)。 */
  reaperIntervalMs: number;
  /** 起動からこの秒数未満のプロセスは reaper の対象外 (登録レース回避)。 既定 180 秒。 */
  reaperMinAgeSec: number;
  /** lost化からLictor treeを回収するまでの復帰猶予。env、既定300秒。 */
  reaperLostGraceSec: number;
  /**
   * session-end 完了通知を待つ猶予 (秒)。超過した ended session は保険として回収する。
   * env `CONCORDIA_REAPER_SESSION_END_GRACE_SEC` (既定 300)。
   */
  reaperSessionEndGraceSec: number;
  /** 停止セッションの続行 nudge の有効/無効。 env `CONCORDIA_STALL_NUDGE_ENABLED` (既定 OFF、spec/feature/personal-contract-auto-stop.md)。 */
  stallNudgeEnabled: boolean;
  /** 停止 nudge の走査間隔 (ms)。 env `CONCORDIA_STALL_NUDGE_INTERVAL_MS` (既定 10 分)。 */
  stallNudgeIntervalMs: number;
  /** transcript 無更新がこの秒数を超えたら「停止」 とみなす。 env `CONCORDIA_STALL_IDLE_SEC` (既定 600=10 分)。 */
  stallIdleSec: number;
  /** 一度 nudge したら次まで空ける秒数。 env `CONCORDIA_STALL_NUDGE_COOLDOWN_SEC` (既定 stallIdleSec と同じ)。 */
  stallNudgeCooldownSec: number;
  /** 委託 run watchdog の走査間隔 (ms)。 env `CONCORDIA_DELEGATION_WATCHDOG_INTERVAL_MS` (既定 30 分)。 */
  delegationWatchdogIntervalMs: number;
  /** Seconds after final_answer/summary before notifying requesters. <=0 disables. */
  idleNudgeSec: number;
  /** Genius 判断カードを採用する最低 score。 */
  inquiryScoreMin: number;
  /** 同一 session/category の inquiry 再送を抑える秒数。 */
  inquiryCacheSec: number;
  /** `discord:<uid>` 等の既定上長。空なら上長メンションしない。 */
  defaultSupervisor: string;
  /** Seconds after final_answer/summary before goal-and-go resumes an opted-in session. */
  goalAndGoIdleSec: number;
  /** Maximum autonomous continuations before a human turn resets the budget. */
  goalAndGoMaxContinuations: number;
  /** Maximum autonomous runtime in seconds before requiring human activity. */
  goalAndGoMaxRuntimeSec: number;
  /** ホストメトリクス採取の有効/無効。 env `CONCORDIA_METRICS_ENABLED` (既定 ON)。 */
  metricsEnabled: boolean;
  /** メトリクス採取間隔 (ms)。 env `CONCORDIA_METRICS_INTERVAL_MS` (既定 30 秒)。 */
  metricsIntervalMs: number;
  /** host_metrics の保持時間 (h)。 env `CONCORDIA_METRICS_RETENTION_HOURS` (既定 24)。 */
  metricsRetentionHours: number;
  /**
   * 中央チャット描画の renderer。 env `CONCORDIA_CHAT_RENDERER`。
   * "cli" | "template"。 空 ("") なら "cli" (claude -p サブスク Haiku)。
   * LUDIARS は API 不使用のため Anthropic API 直叩きは廃止。
   */
  chatRenderer: string;
  /**
   * 中央チャット描画のモデル。 env `CONCORDIA_CHAT_MODEL`。 空なら "haiku"。
   */
  chatModel: string;
  /**
   * /v1/spawn (および /v1/admin/spawn-session) で body.cwd が省略された時に
   * 使う既定の working directory.
   *
   * 解決順:
   *  1. env `CONCORDIA_SPAWN_DEFAULT_CWD` (明示指定、 最優先)
   *  2. 空文字列 (= project 未指定。spawn は fail-closed で拒否)
   *
   * `LUDIARS_ROOT` / workspace root はリポジトリ探索専用で、Session cwd には使わない。
   */
  spawnDefaultCwd: string;
  /**
   * ローカルクローンを並べた作業ルート (Work ページの repo 一覧の走査先)。
   * env `CONCORDIA_WORKSPACE_ROOT` 優先、 無ければ spawnDefaultCwd を流用
   * (= LUDIARS_ROOT)。 空なら Work の repo 一覧は空になる。
   *
   * 複数ルート (`workspaceRoots`) のうち先頭 (= プライマリ)。 Memoria / Lictor
   * 等「単一ルートを前提とする」消費者はこの値を流用する。
   *
   * 実行時は AdminState (schema_meta 永続化 + 設定 GUI) が上書き可能。 ここは既定値。
   */
  workspaceRoot: string;
  /**
   * 走査対象のワークスペースルート群 (= ローカルクローン親の集合)。 先頭が
   * `workspaceRoot` (プライマリ)。 Work ページの repo 走査と Memoria 解決は
   * このリスト全体を対象にする。
   *
   * 解決順:
   *  1. `workspaceRoot` (= CONCORDIA_WORKSPACE_ROOT / 自動既定) を先頭に置く
   *  2. env `CONCORDIA_WORKSPACE_ROOTS` (`;` 区切り) を追加ルートとして連結
   * 正規化パスで重複除去し、 空要素は捨てる。
   *
   * 実行時は AdminState (schema_meta 永続化 + 設定 GUI) が上書き可能。 ここは既定値。
   */
  workspaceRoots: string[];
  /**
   * リポジトリが属する GitHub Organization (例 "LUDIARS")。 PR / repo 操作の
   * owner 解決や delegation 文脈に使う既定値。 env `CONCORDIA_GITHUB_ORG` 優先、
   * 無ければ LUDIARS 運用パスが存在する Windows 機なら "LUDIARS"、 それ以外は空。
   *
   * 実行時は AdminState (schema_meta 永続化 + 設定 GUI) が上書き可能。 ここは既定値。
   */
  githubOrg: string;
}

/**
 * bind host が loopback (= localhost からしか到達できない) かを判定する (pure)。
 *
 * 空 (unset) は既定 bind が `127.0.0.1` なので loopback 扱い。 `0.0.0.0` や `::`、
 * LAN IP / hostname は非 loopback。 IPv6 の角括弧表記 (`[::1]`) も剥がして判定する。
 */
export function isLoopbackHost(host: string | undefined): boolean {
  const h = (host ?? "").trim().toLowerCase().replace(/^\[|\]$/g, "");
  if (!h) return true;
  if (h === "localhost" || h === "::1") return true;
  // 127.0.0.0/8 は全て loopback。
  return /^127\.\d{1,3}\.\d{1,3}\.\d{1,3}$/.test(h);
}

/**
 * concordia.config.json の `server` ブロックを読む。 host / port の既定値はここ
 * (env は override 用)。 ファイルが無ければ空 (= ハードコード既定にフォール) を返すが、
 * ファイルが在って壊れている (JSON parse 失敗) ときは握りつぶさず即 throw する
 * (無言フォールバック禁止 / RULE §7.1)。
 */
export function loadServerFileConfig(probe: ConfigProbe = {}): { host?: string; port?: number } {
  const exists = probe.exists ?? existsSync;
  const path = join(process.cwd(), "concordia.config.json");
  if (!exists(path)) return {};
  const raw = JSON.parse(readFileSync(path, "utf8")) as {
    server?: { host?: unknown; port?: unknown };
  };
  const host = typeof raw?.server?.host === "string" ? raw.server.host : undefined;
  const port = typeof raw?.server?.port === "number" ? raw.server.port : undefined;
  return { host, port };
}

export function loadConfig(env = process.env, probe: ConfigProbe = {}): ConcordiaConfig {
  const file = loadServerFileConfig(probe);
  const explicitSpawnCwd = (env.CONCORDIA_SPAWN_DEFAULT_CWD ?? "").trim();
  // 作業ディレクトリの既定は Excubitor 注入の LUDIARS_ROOT を基準にする (ドライブ非依存)。
  const ludiarsRoot = resolveLudiarsRoot(env);
  // Castra/LUDIARS_ROOT is a repository container and must never become a
  // Session cwd. Only an explicit project cwd remains as the legacy default;
  // spawnSession still rejects it when it equals a configured workspace root.
  const spawnDefaultCwd = explicitSpawnCwd;
  const githubOrg =
    (env.CONCORDIA_GITHUB_ORG ?? "").trim() ||
    (ludiarsRoot ? "LUDIARS" : "");
  const workspaceRoot = (env.CONCORDIA_WORKSPACE_ROOT ?? "").trim() || ludiarsRoot || spawnDefaultCwd;
  const workspaceRoots = dedupeWorkspaceRoots([
    workspaceRoot,
    ...readExtraWorkspaceRoots(env),
  ]);
  return {
    // 既定値は concordia.config.json (env は override 用)。 env を使わない方針。
    host: env.CONCORDIA_HOST ?? file.host ?? "127.0.0.1",
    port: Number(env.CONCORDIA_PORT ?? file.port ?? 11111),
    dbPath: env.CONCORDIA_DB_PATH || defaultDbPath(),
    // Stop hook が turn 終わりごとに発火する制約があるので、 idle ≠ session 終了.
    // 30 分 heartbeat 無しで初めて lost にする (元 5 分は短すぎた).
    lostAfterSec: Number(env.CONCORDIA_LOST_AFTER_SEC ?? "1800"),
    abandonedAfterSec: Number(env.CONCORDIA_ABANDONED_AFTER_SEC ?? "86400"),
    lostPurgeAfterSec: Number(env.CONCORDIA_LOST_PURGE_AFTER_SEC ?? "1800"),
    // session_events は inject の本文と発言者の platform ID を含むので、本文の保存期間 (30 日) に揃える
    // (spec/data/log-retention.md §2、2026-12-06 に 90 日から短縮)。
    purgeAfterDays: readRetentionDaysEnv("CONCORDIA_PURGE_AFTER_DAYS", env.CONCORDIA_PURGE_AFTER_DAYS, 30),
    sweeperIntervalMs: Number(env.CONCORDIA_SWEEPER_INTERVAL_MS ?? "60000"),
    reaperEnabled: (env.CONCORDIA_REAPER_ENABLED ?? "1") !== "0",
    reaperIntervalMs: Number(env.CONCORDIA_REAPER_INTERVAL_MS ?? "300000"),
    reaperMinAgeSec: Number(env.CONCORDIA_REAPER_MIN_AGE_SEC ?? "180"),
    reaperLostGraceSec: Number(env.CONCORDIA_REAPER_LOST_GRACE_SEC ?? "300"),
    reaperSessionEndGraceSec: Number(env.CONCORDIA_REAPER_SESSION_END_GRACE_SEC ?? "300"),
    stallNudgeEnabled: env.CONCORDIA_STALL_NUDGE_ENABLED === "1",
    stallNudgeIntervalMs: Number(env.CONCORDIA_STALL_NUDGE_INTERVAL_MS ?? "600000"),
    // 10 分。 巡回間隔 (stallNudgeIntervalMs) と揃えて「ゴールへ進んでいないセッションを
    // 10 分ごとに確認する」を成立させる (2026-08-09 neco 指示)。 1 時間では、 止まっている
    // セッションを丸 1 時間放置してから初めて声をかけることになっていた。
    stallIdleSec: Number(env.CONCORDIA_STALL_IDLE_SEC ?? "600"),
    stallNudgeCooldownSec: Number(
      env.CONCORDIA_STALL_NUDGE_COOLDOWN_SEC ?? env.CONCORDIA_STALL_IDLE_SEC ?? "600",
    ),
    delegationWatchdogIntervalMs: readPositiveIntegerEnv(env.CONCORDIA_DELEGATION_WATCHDOG_INTERVAL_MS, 1_800_000),
    idleNudgeSec: readIntegerEnv(env.CONCORDIA_IDLE_NUDGE_SEC, 120),
    // NaN を通すと card.score >= NaN が常に false になり、 気付かないまま
    // 全お伺いが self_judge に倒れる。 不正値は既定に戻す。
    inquiryScoreMin: readScoreEnv(env.CONCORDIA_INQUIRY_SCORE_MIN, 0.6),
    inquiryCacheSec: readIntegerEnv(env.CONCORDIA_INQUIRY_CACHE_SEC, 60),
    defaultSupervisor: env.CONCORDIA_DEFAULT_SUPERVISOR ?? "",
    goalAndGoIdleSec: readIntegerEnv(env.CONCORDIA_GOAL_AND_GO_IDLE_SEC, 300),
    goalAndGoMaxContinuations: readIntegerEnv(env.CONCORDIA_GOAL_AND_GO_MAX_CONTINUATIONS, 6),
    goalAndGoMaxRuntimeSec: readIntegerEnv(env.CONCORDIA_GOAL_AND_GO_MAX_RUNTIME_SEC, 7200),
    metricsEnabled: (env.CONCORDIA_METRICS_ENABLED ?? "1") !== "0",
    metricsIntervalMs: Number(env.CONCORDIA_METRICS_INTERVAL_MS ?? "30000"),
    metricsRetentionHours: Number(env.CONCORDIA_METRICS_RETENTION_HOURS ?? "24"),
    chatRenderer: env.CONCORDIA_CHAT_RENDERER ?? "",
    chatModel: env.CONCORDIA_CHAT_MODEL ?? "",
    spawnDefaultCwd,
    workspaceRoot,
    workspaceRoots,
    githubOrg,
  };
}

/**
 * 既定の DB 配置. ユーザ home を汚さない方針なので Concordia サービス直下
 * (起動時の cwd) に置く. .gitignore で除外済.
 */
export function defaultDbPath(): string {
  return join(process.cwd(), "concordia.db");
}

function readIntegerEnv(raw: string | undefined, fallback: number): number {
  if (raw === undefined || raw.trim() === "") return fallback;
  const parsed = Number(raw);
  return Number.isFinite(parsed) ? Math.trunc(parsed) : fallback;
}

/**
 * 個人データの保存期間 (日)。 未設定・空は既定値。 正の整数でなければ投げる。 NaN や 0 を黙って
 * 受けると「消さない」「全部消す」へ化けるため、 起動を止めて気付かせる (spec/data/log-retention.md §2)。
 */
export function readRetentionDaysEnv(name: string, raw: string | undefined, fallback: number): number {
  const value = raw?.trim();
  if (!value) return fallback;
  if (!/^\d+$/.test(value) || Number(value) <= 0) {
    throw new Error(`${name} must be a positive integer (days): ${value}`);
  }
  return Number(value);
}

function readPositiveIntegerEnv(raw: string | undefined, fallback: number): number {
  if (raw === undefined || raw.trim() === "") return fallback;
  const parsed = Number(raw);
  return Number.isFinite(parsed) && parsed > 0 ? Math.floor(parsed) : fallback;
}

/** 0..1 のスコア閾値。 範囲外・非数は既定に戻す。 */
function readScoreEnv(raw: string | undefined, fallback: number): number {
  if (raw === undefined || raw.trim() === "") return fallback;
  const parsed = Number(raw);
  return Number.isFinite(parsed) && parsed >= 0 && parsed <= 1 ? parsed : fallback;
}
