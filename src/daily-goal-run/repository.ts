/**
 * デイリーゴールの Cc 所有の永続化。
 *
 * @implements spec/feature/daily-goal-run.md — 状態の所有者 / CC-DG-INV-02 / CC-INV-03
 *
 * カード投稿は intent を先に保存してから外部副作用を起こす。 結果不明は照合で解消し、
 * 同じ投稿を再送しない。 状態遷移は CAS (WHERE 句) で守る。 旧方式 (専用セッション) の列
 * (run_id / launch_* / session_id) は既存の行のために残すが、 新しくは書かない。
 */

import { dialectOf } from "../db/port/dialect.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";
import { columnNames } from "../db/port/schema-introspection.js";
import type { DbQueryable } from "../db/port/types.js";
import type {
  CheckpointDecision,
  DailyGoal,
  DailyGoalCheckpoint,
  DailyGoalStatus,
  RemainingItem,
  StopReason,
} from "./domain.js";
import type { AlertState } from "./alert-policy.js";

interface GoalRow {
  id: string; date: string; project: string; repo_path: string; goal_text: string; acceptance: string;
  actio_task_ids: string; permissions: string; confirmed_by: string;   confirmed_at: number; status: DailyGoalStatus;
  session_id: string | null; stop_reason: StopReason | null; stopped_by: string | null;
  remaining: string | null; source_message_id: string | null; acceptance_progress: string | null; created_at: number;
  alert_streak_since: number | null; alert_count: number | null;
}

export interface DailyGoalCard {
  id: string;
  /** goal = ゴールごとのカード、 reminder = 9:00 の通知、 summary = 4:00 のまとめ。 refId は goal id か業務日。 */
  kind: "goal" | "reminder" | "summary";
  refId: string;
  revision: number;
  deliveredRevision: number;
  channelId: string | null;
  messageId: string | null;
  intent: boolean;
  deliveryStatus: "pending" | "delivered" | "unknown" | "failed";
  lastError: string | null;
}

export interface TimelineEntry { at: number; text: string }

const ACTIVE = "('confirmed','running')";

async function ensureGoalTables(db: DbQueryable): Promise<void> {
  await execStatements(db, [
    `CREATE TABLE IF NOT EXISTS daily_goals (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, repo_path TEXT NOT NULL, goal_text TEXT NOT NULL,
      acceptance TEXT NOT NULL, actio_task_ids TEXT NOT NULL, permissions TEXT NOT NULL, confirmed_by TEXT NOT NULL,
      confirmed_at INTEGER NOT NULL, status TEXT NOT NULL DEFAULT 'confirmed', session_id TEXT, run_id TEXT,
      launch_state TEXT NOT NULL DEFAULT 'none', launched_at INTEGER, launch_error TEXT, next_launch_at INTEGER,
      stop_reason TEXT, stopped_by TEXT, remaining TEXT, created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL
    )`,
    `CREATE INDEX IF NOT EXISTS daily_goals_date ON daily_goals(date)`,
    `CREATE INDEX IF NOT EXISTS daily_goals_status ON daily_goals(status)`,
    `CREATE TABLE IF NOT EXISTS daily_goal_checkpoints (
      id TEXT PRIMARY KEY, goal_id TEXT NOT NULL, at INTEGER NOT NULL, kind TEXT NOT NULL, evidence TEXT NOT NULL,
      progress INTEGER NOT NULL DEFAULT 0, report TEXT, decision TEXT NOT NULL DEFAULT 'pending'
    )`,
    `CREATE INDEX IF NOT EXISTS daily_goal_checkpoints_goal ON daily_goal_checkpoints(goal_id, at)`,
    `CREATE TABLE IF NOT EXISTS daily_goal_timeline (
      id INTEGER PRIMARY KEY AUTOINCREMENT, goal_id TEXT NOT NULL, at INTEGER NOT NULL, text TEXT NOT NULL
    )`,
    `CREATE INDEX IF NOT EXISTS daily_goal_timeline_goal ON daily_goal_timeline(goal_id, id)`,
    `CREATE TABLE IF NOT EXISTS daily_goal_cards (
      id TEXT PRIMARY KEY, kind TEXT NOT NULL, ref_id TEXT NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
      delivered_revision INTEGER NOT NULL DEFAULT 0, channel_id TEXT, message_id TEXT, intent INTEGER NOT NULL DEFAULT 0,
      delivery_status TEXT NOT NULL DEFAULT 'pending', last_error TEXT, next_attempt_at INTEGER NOT NULL DEFAULT 0
    )`,
    `CREATE TABLE IF NOT EXISTS daily_goal_candidates (
      id TEXT PRIMARY KEY, date TEXT NOT NULL, project TEXT NOT NULL, content TEXT NOT NULL, created_at INTEGER NOT NULL
    )`,
  ]);
  // 候補 (daily_goal_candidates) は撤廃したが、 既存のデータは消さない (新規に書かないだけ)。
  const columns = await columnNames(db, "daily_goals");
  if (!columns.has("source_message_id")) await db.exec("ALTER TABLE daily_goals ADD COLUMN source_message_id TEXT");
  if (!columns.has("acceptance_progress")) await db.exec("ALTER TABLE daily_goals ADD COLUMN acceptance_progress TEXT");
  // 2026-10-14: 不調の通知の続き具合 (CC-DG-INV-12) と、 確認ごとのワンショット判定。
  if (!columns.has("alert_streak_since")) await db.exec("ALTER TABLE daily_goals ADD COLUMN alert_streak_since INTEGER");
  if (!columns.has("alert_count")) await db.exec("ALTER TABLE daily_goals ADD COLUMN alert_count INTEGER NOT NULL DEFAULT 0");
  const checkpointColumns = await columnNames(db, "daily_goal_checkpoints");
  if (!checkpointColumns.has("judgment")) await db.exec("ALTER TABLE daily_goal_checkpoints ADD COLUMN judgment TEXT");
  await db.exec("CREATE UNIQUE INDEX IF NOT EXISTS daily_goals_source_message ON daily_goals(source_message_id) WHERE source_message_id IS NOT NULL");
}

export class DailyGoalRepository {
  private readonly schema: () => Promise<void>;

  constructor(private readonly db: DbQueryable) {
    this.schema = lazySchema(db, ensureGoalTables);
  }

  private decode(raw: unknown): DailyGoal | null {
    if (!raw) return null;
    const r = raw as GoalRow;
    return {
      id: r.id, date: r.date, project: r.project, repoPath: r.repo_path, goalText: r.goal_text,
      acceptance: JSON.parse(r.acceptance) as string[], actioTaskIds: JSON.parse(r.actio_task_ids) as string[],
      permissions: JSON.parse(r.permissions), confirmedBy: JSON.parse(r.confirmed_by), confirmedAt: r.confirmed_at,
      status: r.status, createdAt: r.created_at, alertCount: r.alert_count ?? 0,
      ...(r.session_id ? { sessionId: r.session_id } : {}),
      ...(r.alert_streak_since !== null ? { alertStreakSince: r.alert_streak_since } : {}),
      ...(r.stop_reason ? { stopReason: r.stop_reason } : {}),
      ...(r.stopped_by ? { stoppedBy: r.stopped_by } : {}),
      ...(r.remaining ? { remaining: JSON.parse(r.remaining) as RemainingItem[] } : {}),
      ...(r.source_message_id ? { sourceMessageId: r.source_message_id } : {}),
      ...(r.acceptance_progress ? { acceptanceProgress: JSON.parse(r.acceptance_progress) as Record<string, string[]> } : {}),
    };
  }

  /**
   * 同じ id (登録元の投稿由来) の再送は既存行を返す。 同じ投稿から 2 件目は作らない (CC-DG-INV-02)。
   * 登録した時点で見守り中 (running) にする。 セッションは起動しない (CC-DG-INV-01)。
   */
  async create(goal: Omit<DailyGoal, "status" | "alertCount" | "alertStreakSince">): Promise<{ goal: DailyGoal; created: boolean }> {
    await this.schema();
    const existing = goal.sourceMessageId ? await this.bySourceMessage(goal.sourceMessageId) : null;
    if (existing) return { goal: existing, created: false };
    const info = await this.db.exec(`INSERT INTO daily_goals (id,date,project,repo_path,goal_text,acceptance,actio_task_ids,
      permissions,confirmed_by,confirmed_at,status,launch_state,source_message_id,created_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,'running','none',?,?,?) ON CONFLICT DO NOTHING`, [
      goal.id, goal.date, goal.project, goal.repoPath, goal.goalText, JSON.stringify(goal.acceptance), JSON.stringify(goal.actioTaskIds),
      JSON.stringify(goal.permissions), JSON.stringify(goal.confirmedBy), goal.confirmedAt, goal.sourceMessageId ?? null, goal.createdAt, goal.createdAt
    ]);
    return { goal: (await this.byId(goal.id))!, created: info.changes === 1 };
  }

  async bySourceMessage(messageId: string): Promise<DailyGoal | null> {
    await this.schema();
    return this.decode(await queryOne(this.db, "SELECT * FROM daily_goals WHERE source_message_id=?", [messageId]));
  }

  async byId(id: string): Promise<DailyGoal | null> { await this.schema(); return this.decode(await queryOne(this.db, "SELECT * FROM daily_goals WHERE id=?", [id])); }
  async list(opts: { date?: string; limit?: number } = {}): Promise<DailyGoal[]> {
    await this.schema();
    const limit = Math.max(1, Math.min(200, opts.limit ?? 100));
    const rows = opts.date
      ? (await this.db.query("SELECT * FROM daily_goals WHERE date=? ORDER BY created_at DESC LIMIT ?", [opts.date, limit]))
      : (await this.db.query("SELECT * FROM daily_goals ORDER BY created_at DESC LIMIT ?", [limit]));
    return rows.map((r) => this.decode(r)!);
  }
  async listByStatus(statuses: readonly DailyGoalStatus[]): Promise<DailyGoal[]> {
    await this.schema();
    if (statuses.length === 0) return [];
    return (await this.db.query(`SELECT * FROM daily_goals WHERE status IN (${statuses.map(() => "?").join(",")}) ORDER BY created_at LIMIT 500`, statuses)).map((r) => this.decode(r)!);
  }
  /** 業務日のゴール (登録順)。 */
  async onDate(date: string): Promise<DailyGoal[]> {
    await this.schema();
    return (await this.db.query("SELECT * FROM daily_goals WHERE date=? ORDER BY created_at LIMIT 500", [date])).map((r) => this.decode(r)!);
  }

  /** 受入条件ごとに Cc が実在を確かめた証跡の参照を記録する (到達の照合のたびに上書き)。 */
  async setAcceptanceProgress(id: string, progress: Record<string, string[]>, now: number): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE daily_goals SET acceptance_progress=?, updated_at=? WHERE id=?", [JSON.stringify(progress), now, id]);
  }

  /**
   * 不調の続き具合を CAS で更新する。 読んだ時点の値 (expected) から変わっていれば書かない
   * (同じ確認が重なっても通知の回数を二重に数えない、 CC-DG-INV-12)。
   */
  async setAlertState(id: string, expected: AlertState, next: AlertState, now: number): Promise<boolean> {
    await this.schema();
    return (await this.db.exec(`UPDATE daily_goals SET alert_streak_since=?, alert_count=?, updated_at=?
      WHERE id=? AND alert_streak_since IS NOT DISTINCT FROM ? AND alert_count=? AND status IN ${ACTIVE}`, [next.streakSince, next.count, now, id, expected.streakSince, expected.count])).changes === 1;
  }
  /** 終了の CAS。 既に終わったゴールは変えない。 */
  async finish(id: string, input: { status: Exclude<DailyGoalStatus, "confirmed" | "running">; reason: StopReason; by?: string | null; remaining?: RemainingItem[]; now: number }): Promise<boolean> {
    await this.schema();
    return (await this.db.exec(`UPDATE daily_goals SET status=?, stop_reason=?, stopped_by=?, remaining=?, updated_at=? WHERE id=? AND status IN ${ACTIVE}`, [input.status, input.reason, input.by ?? null, input.remaining ? JSON.stringify(input.remaining) : null, input.now, id])).changes === 1;
  }

  async addCheckpoint(cp: DailyGoalCheckpoint): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT INTO daily_goal_checkpoints (id,goal_id,at,kind,evidence,progress,report,decision,judgment) VALUES (?,?,?,?,?,?,?,?,?) ON CONFLICT DO NOTHING", [cp.id, cp.goalId, cp.at, cp.kind, JSON.stringify(cp.evidence), cp.progress ? 1 : 0, cp.report, cp.decision,
        cp.judgment ? JSON.stringify(cp.judgment) : null
    ]);
  }
  private decodeCheckpoint(raw: unknown): DailyGoalCheckpoint {
    const r = raw as { id: string; goal_id: string; at: number; kind: DailyGoalCheckpoint["kind"]; evidence: string; progress: number; report: string | null; decision: CheckpointDecision; judgment: string | null };
    return { id: r.id, goalId: r.goal_id, at: r.at, kind: r.kind, evidence: JSON.parse(r.evidence), progress: !!r.progress, report: r.report, decision: r.decision,
      judgment: r.judgment ? JSON.parse(r.judgment) : null };
  }
  async checkpoints(goalId: string): Promise<DailyGoalCheckpoint[]> {
    await this.schema();
    return (await this.db.query("SELECT * FROM daily_goal_checkpoints WHERE goal_id=? ORDER BY at, rowid", [goalId])).map((r) => this.decodeCheckpoint(r));
  }
  async lastCheckpoint(goalId: string, kinds?: readonly DailyGoalCheckpoint["kind"][]): Promise<DailyGoalCheckpoint | null> {
    await this.schema();
    const where = kinds?.length ? ` AND kind IN (${kinds.map(() => "?").join(",")})` : "";
    const r = await queryOne(this.db, `SELECT * FROM daily_goal_checkpoints WHERE goal_id=?${where} ORDER BY at DESC, rowid DESC LIMIT 1`, [goalId, ...(kinds ?? [])]);
    return r ? this.decodeCheckpoint(r) : null;
  }
  async addTimeline(goalId: string, at: number, text: string): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT INTO daily_goal_timeline (goal_id,at,text) VALUES (?,?,?)", [goalId, at, text.slice(0, 300)]);
  }
  async timeline(goalId: string, limit = 20): Promise<TimelineEntry[]> {
    await this.schema();
    return (await this.db.query<TimelineEntry>("SELECT at, text FROM daily_goal_timeline WHERE goal_id=? ORDER BY id DESC LIMIT ?", [goalId, limit])).reverse();
  }

  /** カードの版を上げる (無ければ作る)。 配達側が同じ message を編集して追いつく。 */
  async touchCard(id: string, kind: DailyGoalCard["kind"], refId: string): Promise<void> {
    await this.schema();
    await this.db.exec(`INSERT INTO daily_goal_cards (id,kind,ref_id) VALUES (?,?,?)
      ON CONFLICT(id) DO UPDATE SET revision=daily_goal_cards.revision+1,
        delivery_status=CASE WHEN daily_goal_cards.delivery_status='unknown' THEN 'unknown' ELSE 'pending' END`, [id, kind, refId]);
  }
  private decodeCard(raw: unknown): DailyGoalCard {
    const r = raw as { id: string; kind: DailyGoalCard["kind"]; ref_id: string; revision: number; delivered_revision: number; channel_id: string | null; message_id: string | null; intent: number; delivery_status: DailyGoalCard["deliveryStatus"]; last_error: string | null };
    return { id: r.id, kind: r.kind, refId: r.ref_id, revision: r.revision, deliveredRevision: r.delivered_revision, channelId: r.channel_id,
      messageId: r.message_id, intent: !!r.intent, deliveryStatus: r.delivery_status, lastError: r.last_error };
  }
  async card(id: string): Promise<DailyGoalCard | null> { await this.schema(); const r = await queryOne(this.db, "SELECT * FROM daily_goal_cards WHERE id=?", [id]); return r ? this.decodeCard(r) : null; }
  async cardByMessage(messageId: string): Promise<DailyGoalCard | null> { await this.schema(); const r = await queryOne(this.db, "SELECT * FROM daily_goal_cards WHERE message_id=?", [messageId]); return r ? this.decodeCard(r) : null; }
  async pendingCards(now: number): Promise<DailyGoalCard[]> {
    await this.schema();
    return (await this.db.query(`SELECT * FROM daily_goal_cards WHERE delivered_revision<revision AND delivery_status IN ('pending','failed')
      AND next_attempt_at<=? ORDER BY rowid LIMIT 50`, [now])).map((r) => this.decodeCard(r));
  }
  /** 新規投稿の intent。 既に投稿 (または投稿を試みた) カードは通らない。 */
  async claimCard(id: string, channelId: string): Promise<boolean> {
    await this.schema();
    return (await this.db.exec("UPDATE daily_goal_cards SET intent=1, channel_id=?, delivery_status='unknown' WHERE id=? AND intent=0 AND message_id IS NULL", [channelId, id])).changes === 1;
  }
  async saveCard(id: string, revision: number, channelId: string, messageId: string): Promise<void> {
    await this.schema();
    await this.db.exec(`UPDATE daily_goal_cards SET channel_id=?, message_id=?, delivered_revision=${dialectOf(this.db).greater("delivered_revision", "?")},
      delivery_status=CASE WHEN revision<=? THEN 'delivered' ELSE 'pending' END, last_error=NULL WHERE id=?`, [channelId, messageId, revision, revision, id]);
  }
  /** Discord が明確に拒否した (作られていない) ときだけ intent を戻す。 */
  async cardRejected(id: string, error: string, now: number): Promise<void> {
    await this.schema();
    await this.db.exec(`UPDATE daily_goal_cards SET intent=CASE WHEN message_id IS NULL THEN 0 ELSE intent END, delivery_status='failed',
      last_error=?, next_attempt_at=? WHERE id=?`, [error.slice(0, 2000), now + 60_000, id]);
  }
  async cardUnknown(id: string, error: string): Promise<void> {
    await this.schema();
    await this.db.exec("UPDATE daily_goal_cards SET delivery_status='unknown', last_error=? WHERE id=?", [error.slice(0, 2000), id]);
  }
  /** 結果不明の新規投稿 (intent=1, message 未保存) を照合待ちとして返す。 */
  async unknownCards(): Promise<DailyGoalCard[]> {
    await this.schema();
    return (await this.db.query("SELECT * FROM daily_goal_cards WHERE delivery_status='unknown' AND message_id IS NULL AND intent=1 ORDER BY rowid LIMIT 20")).map((r) => this.decodeCard(r));
  }
}
