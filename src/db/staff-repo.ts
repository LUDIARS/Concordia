/**
 * 社員名簿 (staff_members) repository。
 *
 * LLM にアクセスした platform ユーザを「記録時にサーバーでのプロファイル名を取得して」
 * 1 行ずつ残し、 役職 (staff / manager / executive) を WebUI から設定する。 役職は
 * 人間が設定するものなので、 自動記録 (touch) では絶対に上書きしない。
 *
 * 将来 Cernere の個人データと連携する可能性があるが、 今は切り離して Concordia 単独で運用する
 * (spec/feature/staff-roster.md §7 残課題)。
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

import {
  STAFF_ROLES,
  capabilityAllowed,
  isStaffRole,
  type StaffCapability,
  type StaffRole,
} from "../staff/roles.js";
import { HQ_STAFF_ROLES_KEY, higherRole, hqRoleOf, parseHqStaffRoles } from "../staff/hq-staff-roles.js";

export type StaffPlatform = "discord" | "slack";

export interface StaffMemberRow {
  platform: StaffPlatform;
  platform_user_id: string;
  /** platform 全体の表示名 (Discord global name / username)。 */
  display_name: string;
  /** サーバー (guild / workspace) でのプロファイル名。 空なら未取得。 */
  profile_name: string;
  role: StaffRole;
  note: string;
  first_seen_at: number;
  last_seen_at: number;
  /** 役職・メモを人間が更新した時刻。 */
  updated_at: number;
}

export interface TouchStaffMemberInput {
  platform: StaffPlatform;
  platformUserId: string;
  displayName?: string;
  profileName?: string;
}

export interface UpdateStaffMemberInput {
  role?: StaffRole;
  note?: string;
}

function toRow(raw: Record<string, unknown> | undefined): StaffMemberRow | null {
  if (!raw) return null;
  // 役職列に想定外の値が入っていても権限を与えないよう staff に丸める。
  const role = isStaffRole(raw.role) ? raw.role : "staff";
  return { ...(raw as unknown as StaffMemberRow), role };
}

export class StaffRepo {
  constructor(private readonly db: DbQueryable) {}

  /**
   * LLM アクセスを検知したときの記録。 初回は role=staff (ヒラ社員) で作り、 以降は
   * 表示名・プロファイル名・最終アクセス時刻だけを更新する。 プロファイル名は取得できた
   * ときだけ上書きし、 空文字で既存の名前を潰さない。
   */
  async touch(input: TouchStaffMemberInput): Promise<StaffMemberRow | null> {
    const userId = input.platformUserId.trim();
    if (!userId) return null;
    return inWriteTransaction(this.db, async (tx) => {
      await touchOn(tx, input.platform, userId, input);
      return findOn(tx, input.platform, userId);
    });
  }

  async find(platform: StaffPlatform, platformUserId: string): Promise<StaffMemberRow | null> {
    return findOn(this.db, platform, platformUserId);
  }

  /**
   * 権限判定の唯一の入口。 未登録は null (= ヒラ社員相当) を返す。
   * 拠点では本社から配られた役職 (SPEC-FED-STAFF-ROLES) と比べて高いほうを返す。
   */
  async roleOf(platform: StaffPlatform, platformUserId: string): Promise<StaffRole | null> {
    const local = (await this.find(platform, platformUserId))?.role ?? null;
    return higherRole(local, hqRoleOf(await this.hqStaffRoles(), platform, platformUserId.trim()));
  }

  /** 本社から配られた役職 (拠点だけが持つ。 本社自身・連合なしでは空)。 */
  private async hqStaffRoles() {
    const row = await queryOne<{ value: string }>(this.db, `SELECT value FROM schema_meta WHERE key = ?`, [HQ_STAFF_ROLES_KEY]);
    return parseHqStaffRoles(row?.value);
  }

  async list(options: { platform?: StaffPlatform } = {}): Promise<StaffMemberRow[]> {
    const rows = options.platform
      ? await this.db.query(`SELECT * FROM staff_members WHERE platform = ? ORDER BY last_seen_at DESC`, [options.platform])
      : await this.db.query(`SELECT * FROM staff_members ORDER BY last_seen_at DESC`);
    return rows.map((raw) => toRow(raw)!);
  }

  /** 役職 / メモの更新 (人間の操作)。 存在しない行は作らない。 */
  async update(
    platform: StaffPlatform,
    platformUserId: string,
    patch: UpdateStaffMemberInput,
  ): Promise<StaffMemberRow | null> {
    return inWriteTransaction(this.db, (tx) => updateOn(tx, platform, platformUserId, patch));
  }

  /**
   * 名簿への手動追加。 まだ発言していないユーザに先に役職を与えるための入口
   * (Discord user ID を直接入力する)。 既存行があれば役職だけ更新する。
   */
  async upsertManual(input: TouchStaffMemberInput & { role: StaffRole; note?: string }): Promise<StaffMemberRow | null> {
    const userId = input.platformUserId.trim();
    if (!userId) return null;
    return inWriteTransaction(this.db, async (tx) => {
      await touchOn(tx, input.platform, userId, input);
      const created = await findOn(tx, input.platform, userId);
      if (!created) return null;
      return updateOn(tx, input.platform, created.platform_user_id, {
        role: input.role,
        note: input.note ?? created.note,
      });
    });
  }

  async remove(platform: StaffPlatform, platformUserId: string): Promise<boolean> {
    const userId = platformUserId.trim();
    if (!userId) return false;
    const result = await this.db.exec(
      `DELETE FROM staff_members WHERE platform = ? AND platform_user_id = ?`,
      [platform, userId],
    );
    return result.changes > 0;
  }

  /**
   * ある操作を実行できる社員の人数 (platform 別)。 リアクションワークフローの
   * 「実行可能ユーザーなし」判定に使う。
   */
  async countByCapability(platform: StaffPlatform, capability: StaffCapability): Promise<number> {
    const byRole = (await this.counts())[platform];
    return STAFF_ROLES.reduce(
      (total, role) => total + (capabilityAllowed(role, capability) ? byRole[role] : 0),
      0,
    );
  }

  /** platform / 役職ごとの件数 (WebUI のサマリと「執行役員が未登録」警告に使う)。 */
  async counts(): Promise<Record<StaffPlatform, Record<StaffRole, number>>> {
    const empty = (): Record<StaffRole, number> => ({ staff: 0, manager: 0, executive: 0 });
    const out: Record<StaffPlatform, Record<StaffRole, number>> = {
      discord: empty(),
      slack: empty(),
    };
    const rows = await this.db.query<{ platform: string; role: string; n: number }>(
      `SELECT platform, role, COUNT(*) AS n FROM staff_members GROUP BY platform, role`,
    );
    for (const row of rows) {
      if (row.platform !== "discord" && row.platform !== "slack") continue;
      if (!isStaffRole(row.role)) continue;
      out[row.platform][row.role] = row.n;
    }
    return out;
  }
}

async function findOn(db: DbQueryable, platform: StaffPlatform, platformUserId: string): Promise<StaffMemberRow | null> {
  const userId = platformUserId.trim();
  if (!userId) return null;
  return toRow(await queryOne<Record<string, unknown>>(
    db,
    `SELECT * FROM staff_members WHERE platform = ? AND platform_user_id = ?`,
    [platform, userId],
  ) ?? undefined);
}

async function touchOn(db: DbQueryable, platform: StaffPlatform, userId: string, input: TouchStaffMemberInput): Promise<void> {
  const now = Date.now();
  const displayName = (input.displayName ?? "").trim();
  const profileName = (input.profileName ?? "").trim();
  await db.exec(`
    INSERT INTO staff_members(
      platform, platform_user_id, display_name, profile_name,
      role, note, first_seen_at, last_seen_at, updated_at
    )
    VALUES (?, ?, ?, ?, 'staff', '', ?, ?, ?)
    ON CONFLICT(platform, platform_user_id) DO UPDATE SET
      display_name  = CASE WHEN excluded.display_name  <> '' THEN excluded.display_name  ELSE staff_members.display_name  END,
      profile_name  = CASE WHEN excluded.profile_name  <> '' THEN excluded.profile_name  ELSE staff_members.profile_name  END,
      last_seen_at  = excluded.last_seen_at
  `, [platform, userId, displayName, profileName, now, now, now]);
}

async function updateOn(
  db: DbQueryable,
  platform: StaffPlatform,
  platformUserId: string,
  patch: UpdateStaffMemberInput,
): Promise<StaffMemberRow | null> {
  const current = await findOn(db, platform, platformUserId);
  if (!current) return null;
  await db.exec(`
    UPDATE staff_members SET role = ?, note = ?, updated_at = ?
    WHERE platform = ? AND platform_user_id = ?
  `, [
    patch.role ?? current.role,
    patch.note ?? current.note,
    Date.now(),
    platform,
    current.platform_user_id,
  ]);
  return findOn(db, platform, current.platform_user_id);
}
