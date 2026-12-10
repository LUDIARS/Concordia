/**
 * 子会社 (subsidiary) + 許可 delegation + ロック + 監査ログ の repository。
 *
 * spec/feature/subsidiary-delegation.md §4 が schema の正本。
 * token (bot/app) は secret-box 暗号化済みの値を保存する (平文厳禁)。
 */

import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";
import { inWriteTransaction } from "./port/write-transaction.js";
import { randomUUID } from "node:crypto";
import { applyDelegationProviderPolicy } from "../delegation/provider-policy.js";

export type SubsidiaryPlatform = "discord" | "slack";

/**
 * 窓口の種別。
 *  - subsidiary: 別サーバ (出張先) の子会社。 専用 Bot を guild に接続する。
 *  - desk:       本社サーバ内に依頼チャンネルを 1 本置くだけの軽量窓口。 Bot は起動せず、
 *                本社 Bot がそのチャンネルの依頼を同じガードゲートへ流す。
 * ガード / ハーネスルール / ロック / 監査 / 日次予算 / 所有 delegation は両者で共通。
 * spec/feature/subsidiary-delegation.md §9。
 */
export type SubsidiaryMode = "subsidiary" | "desk";

export interface SubsidiaryRow {
  id: string;
  name: string;
  display_name: string;
  description: string;
  platform: SubsidiaryPlatform;
  mode: SubsidiaryMode;
  enabled: number;
  guild_id: string | null;
  application_id: string | null;
  channel_id: string | null;
  bot_token_enc: string | null;
  app_token_enc: string | null;
  guard_model: string;
  guard_scope: string;
  home_cwd: string | null;
  /** 子会社が起動する delegation の既定チーム。NULL はチーム未指定。 */
  default_team_id: string | null;
  created_at: number;
  updated_at: number;
}

/**
 * 子会社が「所有する」 delegation の複製定義 (1 行 = 1 つの所有 delegation)。
 * グローバル delegation_templates から clone した時点のコピーで、 以降は独立編集可。
 * cwd / project はここで管理する (subsidiary.home_cwd は廃止)。
 */
export interface SubsidiaryDelegationRow {
  subsidiary_id: string;
  call_name: string;
  is_default: number;
  title: string;
  description: string;
  target_provider: string;
  model: string | null;
  prompt_template: string;
  input_schema: string;          // JSON string
  default_cwd: string | null;
  project: string | null;
  emoji: string;
  created_at: number;
  updated_at: number;
}

/** 所有 delegation の作成/更新 input (call_name はキーなので create 専用)。 */
export interface UpsertOwnedDelegationInput {
  call_name: string;
  is_default?: boolean;
  title?: string;
  description?: string;
  target_provider?: string;
  model?: string | null;
  prompt_template?: string;
  input_schema?: string;         // JSON string
  default_cwd?: string | null;
  project?: string | null;
  emoji?: string;
}

export interface SubsidiaryLockRow {
  id: number;
  subsidiary_id: string;
  platform: string;
  platform_user_id: string;
  user_label: string;
  reason: string;
  locked_at: number;
}

export interface SubsidiaryRequestRow {
  id: string;
  subsidiary_id: string;
  platform: string;
  platform_user_id: string;
  user_label: string;
  instruction: string;
  decision: "allow" | "deny";
  reason: string;
  violations_json: string;
  matched_call_name: string | null;
  locked: number;
  run_id: string | null;
  guard_model: string;
  guard_raw: string;
  created_at: number;
}

export type SubsidiaryDeployNotifyKind = "discord" | "slack" | "subsidiary-channel";
export interface SubsidiaryDeployNotifyRow { subsidiary_id: string; kind: SubsidiaryDeployNotifyKind; target: string; enabled: number; }

export interface CreateSubsidiaryInput {
  name: string;
  display_name?: string;
  description?: string;
  platform?: SubsidiaryPlatform;
  mode?: SubsidiaryMode;
  enabled?: boolean;
  guild_id?: string | null;
  application_id?: string | null;
  channel_id?: string | null;
  bot_token_enc?: string | null;
  app_token_enc?: string | null;
  guard_model?: string;
  guard_scope?: string;
  default_team_id?: string | null;
}

export interface UpdateSubsidiaryInput {
  display_name?: string;
  description?: string;
  platform?: SubsidiaryPlatform;
  mode?: SubsidiaryMode;
  enabled?: boolean;
  guild_id?: string | null;
  application_id?: string | null;
  channel_id?: string | null;
  /** undefined=据え置き / null=クリア / 値=暗号化済み token を保存 */
  bot_token_enc?: string | null;
  app_token_enc?: string | null;
  guard_model?: string;
  guard_scope?: string;
  default_team_id?: string | null;
}

export class SubsidiaryRepo {
  constructor(private readonly db: DbQueryable) {}

  async listDeployNotify(subsidiaryId: string): Promise<SubsidiaryDeployNotifyRow[]> {
    return await this.db.query<SubsidiaryDeployNotifyRow>("SELECT subsidiary_id, kind, target, enabled FROM subsidiary_deploy_notify WHERE subsidiary_id = ? ORDER BY kind, target", [subsidiaryId]);
  }

  async replaceDeployNotify(subsidiaryId: string, targets: readonly Omit<SubsidiaryDeployNotifyRow, "subsidiary_id">[]): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec("DELETE FROM subsidiary_deploy_notify WHERE subsidiary_id = ?", [subsidiaryId]);
      for (const target of targets) {
        await tx.exec("INSERT INTO subsidiary_deploy_notify(subsidiary_id, kind, target, enabled) VALUES (?, ?, ?, ?)",
          [subsidiaryId, target.kind, target.target, target.enabled]);
      }
    });
  }

  // ── subsidiaries ──────────────────────────────────────────

  async create(input: CreateSubsidiaryInput): Promise<SubsidiaryRow> {
    const id = randomUUID();
    const now = Date.now();
    await this.db.exec(`
      INSERT INTO subsidiaries(
        id, name, display_name, description, platform, mode, enabled,
        guild_id, application_id, channel_id, bot_token_enc, app_token_enc,
        guard_model, guard_scope, default_team_id,
        created_at, updated_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [id,
      input.name,
      input.display_name ?? "",
      input.description ?? "",
      input.platform ?? "discord",
      input.mode ?? "subsidiary",
      input.enabled ? 1 : 0,
      input.guild_id ?? null,
      input.application_id ?? null,
      input.channel_id ?? null,
      input.bot_token_enc ?? null,
      input.app_token_enc ?? null,
      input.guard_model?.trim() || "sonnet",
      input.guard_scope ?? "",
      input.default_team_id ?? null,
      now,
      now]);
    return (await this.find(id))!;
  }

  async update(id: string, patch: UpdateSubsidiaryInput): Promise<SubsidiaryRow | null> {
    const cur = await this.find(id);
    if (!cur) return null;
    await this.db.exec(`
      UPDATE subsidiaries SET
        display_name   = ?,
        description    = ?,
        platform       = ?,
        mode           = ?,
        enabled        = ?,
        guild_id       = ?,
        application_id = ?,
        channel_id     = ?,
        bot_token_enc  = ?,
        app_token_enc  = ?,
        guard_model    = ?,
        guard_scope    = ?,
        default_team_id = ?,
        updated_at     = ?
      WHERE id = ?
    `, [patch.display_name ?? cur.display_name,
      patch.description ?? cur.description,
      patch.platform ?? cur.platform,
      patch.mode ?? cur.mode,
      patch.enabled === undefined ? cur.enabled : (patch.enabled ? 1 : 0),
      patch.guild_id !== undefined ? patch.guild_id : cur.guild_id,
      patch.application_id !== undefined ? patch.application_id : cur.application_id,
      patch.channel_id !== undefined ? patch.channel_id : cur.channel_id,
      patch.bot_token_enc !== undefined ? patch.bot_token_enc : cur.bot_token_enc,
      patch.app_token_enc !== undefined ? patch.app_token_enc : cur.app_token_enc,
      patch.guard_model?.trim() || cur.guard_model,
      patch.guard_scope ?? cur.guard_scope,
      patch.default_team_id !== undefined ? patch.default_team_id : cur.default_team_id,
      Date.now(),
      id]);
    return await this.find(id);
  }

  async delete(id: string): Promise<boolean> {
    return await inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`DELETE FROM subsidiary_delegations WHERE subsidiary_id = ?`, [id]);
      await tx.exec(`DELETE FROM subsidiary_locks WHERE subsidiary_id = ?`, [id]);
      await tx.exec(`DELETE FROM subsidiary_requests WHERE subsidiary_id = ?`, [id]);
      await tx.exec(`DELETE FROM subsidiary_projects WHERE subsidiary_id = ?`, [id]);
      return (await tx.exec(`DELETE FROM subsidiaries WHERE id = ?`, [id])).changes > 0;
    });
  }

  // ── 関係 project (Test forum の掲載範囲) ────────────────────

  /**
   * 子会社が関係する project 名の集合。 空 = 未設定で、 掲載側は「1 件も出さない」、
   * 起動側は「1 件も起動しない」と解釈する (未設定を全許可にすると情報・権限境界が消えるため)。
   */
  async listProjects(subsidiaryId: string): Promise<string[]> {
    return (await this.db.query<{ project: string }>(`SELECT project FROM subsidiary_projects WHERE subsidiary_id = ? ORDER BY project ASC`, [subsidiaryId])).map((row) => row.project);
  }

  /** 関係 project を丸ごと置き換える (空配列で未設定に戻す)。 */
  async setProjects(subsidiaryId: string, projects: readonly string[]): Promise<string[]> {
    const normalized = [...new Set(projects.map((p) => p.trim()).filter(Boolean))];
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`DELETE FROM subsidiary_projects WHERE subsidiary_id = ?`, [subsidiaryId]);
      for (const project of normalized) {
        await tx.exec(`INSERT OR IGNORE INTO subsidiary_projects(subsidiary_id, project) VALUES (?, ?)`, [subsidiaryId, project]);
      }
    });
    return await this.listProjects(subsidiaryId);
  }

  /**
   * 通知対象 project (デプロイ / リリース通知の配送判定にだけ使う)。
   * 関係 project (`subsidiary_projects`) とは独立で、Test forum / spawn / ゲートには効かない。
   */
  async listDeployProjects(subsidiaryId: string): Promise<string[]> {
    return (await this.db.query<{ project: string }>(`SELECT project FROM subsidiary_deploy_projects WHERE subsidiary_id = ? ORDER BY project ASC`, [subsidiaryId])).map((row) => row.project);
  }

  /** 通知対象 project を丸ごと置き換える (空配列で未設定 = その子会社へは通知しない)。 */
  async setDeployProjects(subsidiaryId: string, projects: readonly string[]): Promise<string[]> {
    const normalized = [...new Set(projects.map((p) => p.trim()).filter(Boolean))];
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`DELETE FROM subsidiary_deploy_projects WHERE subsidiary_id = ?`, [subsidiaryId]);
      for (const project of normalized) {
        await tx.exec(`INSERT OR IGNORE INTO subsidiary_deploy_projects(subsidiary_id, project) VALUES (?, ?)`, [subsidiaryId, project]);
      }
    });
    return await this.listDeployProjects(subsidiaryId);
  }

  /** 全子会社の関係 project 割当を一括で返す (project registry の所属表示用)。 */
  async listProjectAssignments(): Promise<Array<{ subsidiary_id: string; project: string }>> {
    return await this.db.query<{ subsidiary_id: string; project: string }>("SELECT subsidiary_id, project FROM subsidiary_projects ORDER BY subsidiary_id");
  }

  /** project 名の関係会社集合を置き換える (空配列で本社のみ)。 */
  async assignProjectToSubsidiaries(project: string, subsidiaryIds: readonly string[]): Promise<void> {
    const name = project.trim();
    if (!name) return;
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec("DELETE FROM subsidiary_projects WHERE project = ? COLLATE NOCASE", [name]);
      for (const subsidiaryId of new Set(subsidiaryIds)) {
        await tx.exec("INSERT OR IGNORE INTO subsidiary_projects(subsidiary_id, project) VALUES (?, ?)", [subsidiaryId, name]);
      }
    });
  }

  /** project 名の編集時に、既存の所属を新しい名前へ原子的に引き継ぐ。 */
  async moveProjectAssignment(fromProject: string, toProject: string): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      const current = await tx.query<{ subsidiary_id: string }>(`SELECT DISTINCT subsidiary_id FROM subsidiary_projects
         WHERE project = ? COLLATE NOCASE OR project = ? COLLATE NOCASE`, [fromProject, toProject]);
      await tx.exec("DELETE FROM subsidiary_projects WHERE project = ? COLLATE NOCASE OR project = ? COLLATE NOCASE", [fromProject, toProject]);
      for (const row of current) {
        await tx.exec("INSERT INTO subsidiary_projects(subsidiary_id, project) VALUES (?, ?)", [row.subsidiary_id, toProject]);
      }
    });
  }

  async find(id: string): Promise<SubsidiaryRow | null> {
    return (await queryOne<SubsidiaryRow>(this.db, `SELECT * FROM subsidiaries WHERE id = ?`, [id])) ?? null;
  }

  async findByName(name: string): Promise<SubsidiaryRow | null> {
    return (await queryOne<SubsidiaryRow>(this.db, `SELECT * FROM subsidiaries WHERE name = ?`, [name])) ?? null;
  }

  async list(): Promise<SubsidiaryRow[]> {
    return await this.db.query<SubsidiaryRow>(`SELECT * FROM subsidiaries ORDER BY name ASC`);
  }

  async listEnabled(): Promise<SubsidiaryRow[]> {
    return await this.db.query<SubsidiaryRow>(`SELECT * FROM subsidiaries WHERE enabled = 1 ORDER BY name ASC`);
  }

  /** 専用 Bot を起動する子会社だけ (desk は本社 Bot に相乗りするので Bot を持たない)。 */
  async listEnabledBots(): Promise<SubsidiaryRow[]> {
    return await this.db.query<SubsidiaryRow>(`SELECT * FROM subsidiaries WHERE enabled = 1 AND mode = 'subsidiary' ORDER BY name ASC`);
  }

  /** 本社サーバ内の軽量窓口 (desk) だけ。 本社 Bot が起動時にこれを受付チャンネルへ配線する。 */
  async listEnabledDesks(): Promise<SubsidiaryRow[]> {
    return await this.db.query<SubsidiaryRow>(`SELECT * FROM subsidiaries WHERE enabled = 1 AND mode = 'desk' ORDER BY name ASC`);
  }

  // ── 所有 delegation (子会社が複製所有する定義) ──────────────

  async listDelegations(subsidiaryId: string): Promise<SubsidiaryDelegationRow[]> {
    return await this.db.query<SubsidiaryDelegationRow>(`SELECT * FROM subsidiary_delegations WHERE subsidiary_id = ? ORDER BY is_default DESC, call_name ASC`, [subsidiaryId]);
  }

  async findDelegation(subsidiaryId: string, callName: string): Promise<SubsidiaryDelegationRow | null> {
    return (await queryOne<SubsidiaryDelegationRow>(this.db, `SELECT * FROM subsidiary_delegations WHERE subsidiary_id = ? AND call_name = ?`, [subsidiaryId, callName])) ?? null;
  }

  /**
   * 所有 delegation を 1 件作成/更新する (call_name がキー)。 既存があれば与えられた
   * フィールドのみ更新 (undefined は据え置き)、 無ければ新規作成する。
   */
  async upsertDelegation(subsidiaryId: string, input: UpsertOwnedDelegationInput): Promise<SubsidiaryDelegationRow> {
    const cur = await this.findDelegation(subsidiaryId, input.call_name);
    const now = Date.now();
    if (cur) {
      await this.db.exec(`
        UPDATE subsidiary_delegations SET
          is_default = ?, title = ?, description = ?, target_provider = ?, model = ?,
          prompt_template = ?, input_schema = ?, default_cwd = ?, project = ?, emoji = ?,
          updated_at = ?
        WHERE subsidiary_id = ? AND call_name = ?
      `, [input.is_default === undefined ? cur.is_default : (input.is_default ? 1 : 0),
        input.title ?? cur.title,
        input.description ?? cur.description,
        applyDelegationProviderPolicy(input.target_provider ?? cur.target_provider),
        input.model !== undefined ? input.model : cur.model,
        input.prompt_template ?? cur.prompt_template,
        input.input_schema ?? cur.input_schema,
        input.default_cwd !== undefined ? input.default_cwd : cur.default_cwd,
        input.project !== undefined ? input.project : cur.project,
        input.emoji ?? cur.emoji,
        now,
        subsidiaryId, input.call_name]);
    } else {
      await this.db.exec(`
        INSERT INTO subsidiary_delegations(
          subsidiary_id, call_name, is_default, title, description, target_provider, model,
          prompt_template, input_schema, default_cwd, project, emoji, created_at, updated_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `, [subsidiaryId, input.call_name, input.is_default ? 1 : 0,
        input.title ?? "", input.description ?? "", applyDelegationProviderPolicy(input.target_provider ?? "claude"),
        input.model ?? null, input.prompt_template ?? "", input.input_schema ?? "[]",
        input.default_cwd ?? null, input.project ?? null, input.emoji ?? "", now, now]);
    }
    return (await this.findDelegation(subsidiaryId, input.call_name))!;
  }

  async removeDelegation(subsidiaryId: string, callName: string): Promise<boolean> {
    return (await this.db.exec(`DELETE FROM subsidiary_delegations WHERE subsidiary_id = ? AND call_name = ?`, [subsidiaryId, callName])).changes > 0;
  }

  /** is_default を 1 件だけ立てる (他は 0 に落とす)。 call_name 不在なら false。 */
  async setDefaultDelegation(subsidiaryId: string, callName: string): Promise<boolean> {
    return await inWriteTransaction(this.db, async (tx) => {
      const found = await queryOne(tx, `SELECT 1 FROM subsidiary_delegations WHERE subsidiary_id = ? AND call_name = ?`, [subsidiaryId, callName]);
      if (!found) return false;
      await tx.exec(`UPDATE subsidiary_delegations SET is_default = 0 WHERE subsidiary_id = ?`, [subsidiaryId]);
      await tx.exec(`UPDATE subsidiary_delegations SET is_default = 1 WHERE subsidiary_id = ? AND call_name = ?`, [subsidiaryId, callName]);
      return true;
    });
  }

  /** 既定 delegation 行 (is_default=1)。 無ければ最初の 1 件 → null。 */
  async defaultDelegation(subsidiaryId: string): Promise<SubsidiaryDelegationRow | null> {
    const rows = await this.listDelegations(subsidiaryId);
    return rows.find((r) => r.is_default === 1) ?? rows[0] ?? null;
  }

  // ── locks ──────────────────────────────────────────────────

  async isLocked(subsidiaryId: string, platform: string, platformUserId: string): Promise<boolean> {
    const row = await queryOne(this.db, `SELECT 1 FROM subsidiary_locks WHERE subsidiary_id = ? AND platform = ? AND platform_user_id = ?`, [subsidiaryId, platform, platformUserId]);
    return !!row;
  }

  async lock(input: {
    subsidiary_id: string;
    platform: string;
    platform_user_id: string;
    user_label?: string;
    reason?: string;
  }): Promise<void> {
    await this.db.exec(`
      INSERT INTO subsidiary_locks(subsidiary_id, platform, platform_user_id, user_label, reason, locked_at)
      VALUES (?, ?, ?, ?, ?, ?)
      ON CONFLICT(subsidiary_id, platform, platform_user_id) DO UPDATE SET
        user_label = excluded.user_label,
        reason     = excluded.reason,
        locked_at  = excluded.locked_at
    `, [input.subsidiary_id,
      input.platform,
      input.platform_user_id,
      input.user_label ?? "",
      input.reason ?? "",
      Date.now()]);
  }

  async unlock(subsidiaryId: string, platform: string, platformUserId: string): Promise<boolean> {
    return (await this.db.exec(`DELETE FROM subsidiary_locks WHERE subsidiary_id = ? AND platform = ? AND platform_user_id = ?`, [subsidiaryId, platform, platformUserId])).changes > 0;
  }

  async listLocks(subsidiaryId: string): Promise<SubsidiaryLockRow[]> {
    return await this.db.query<SubsidiaryLockRow>(`SELECT * FROM subsidiary_locks WHERE subsidiary_id = ? ORDER BY locked_at DESC`, [subsidiaryId]);
  }

  // ── requests (監査ログ) ────────────────────────────────────

  async recordRequest(input: {
    subsidiary_id: string;
    platform: string;
    platform_user_id: string;
    user_label?: string;
    instruction: string;
    decision: "allow" | "deny";
    reason?: string;
    violations?: string[];
    matched_call_name?: string | null;
    locked?: boolean;
    run_id?: string | null;
    guard_model?: string;
    guard_raw?: string;
  }): Promise<SubsidiaryRequestRow> {
    const id = randomUUID();
    await this.db.exec(`
      INSERT INTO subsidiary_requests(
        id, subsidiary_id, platform, platform_user_id, user_label, instruction,
        decision, reason, violations_json, matched_call_name, locked, run_id,
        guard_model, guard_raw, created_at
      ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [id,
      input.subsidiary_id,
      input.platform,
      input.platform_user_id,
      input.user_label ?? "",
      input.instruction,
      input.decision,
      input.reason ?? "",
      JSON.stringify(input.violations ?? []),
      input.matched_call_name ?? null,
      input.locked ? 1 : 0,
      input.run_id ?? null,
      input.guard_model ?? "",
      input.guard_raw ?? "",
      Date.now()]);
    return (await queryOne<SubsidiaryRequestRow>(this.db, `SELECT * FROM subsidiary_requests WHERE id = ?`, [id]))!;
  }

  async recentRequests(subsidiaryId: string, limit = 100): Promise<SubsidiaryRequestRow[]> {
    return await this.db.query<SubsidiaryRequestRow>(`SELECT * FROM subsidiary_requests WHERE subsidiary_id = ? ORDER BY created_at DESC LIMIT ?`, [subsidiaryId, limit]);
  }

  /**
   * 子会社の受信依頼を decision 別に集計する (sinceMs 以降のみ)。 Monitor の子会社カードで
   * 「直近 N 時間でガードが何件 allow/deny したか」を一目で出すための軽量カウント。
   * created_at は ms (Date.now())。 sinceMs を渡さなければ全期間。
   */
  async countRequestsSince(subsidiaryId: string, sinceMs = 0): Promise<{ allow: number; deny: number }> {
    const rows = await this.db.query<{ decision: "allow" | "deny"; n: number }>(`SELECT decision, COUNT(*) AS n FROM subsidiary_requests
         WHERE subsidiary_id = ? AND created_at >= ? GROUP BY decision`, [subsidiaryId, sinceMs]);
    const out = { allow: 0, deny: 0 };
    for (const r of rows) {
      if (r.decision === "allow") out.allow = r.n;
      else if (r.decision === "deny") out.deny = r.n;
    }
    return out;
  }
}
