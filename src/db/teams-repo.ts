import { randomUUID } from "node:crypto";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

export interface TeamRow {
  id: string;
  /** 所有する子会社。NULL は本社チーム。 */
  subsidiary_id: string | null;
  /** 所属部署 (spec/feature/departments.md)。 NULL = 部署に属さない。 */
  department_id?: string | null;
  name: string;
  slug: string;
  settings_json: string;
  rules_text: string;
  discord_category_id: string | null;
  /**
   * 一時停止した時刻 (epoch-ms)。 NULL = 稼働中。
   * 一時停止中のチームは定時 fanout (朝礼 / 定例 / issue scout / タスク整理) の
   * 対象から外れる。 手動の spawn / チーム面への投稿は止めない (アーカイブではない)。
   */
  suspended_at: number | null;
  created_at: number;
  updated_at: number;
}

export interface TeamWriteInput {
  name: string;
  slug: string;
  /** 作成後は API から移動しない。NULL は本社チーム。 */
  subsidiary_id?: string | null;
  /** 所属部署。 会社が一致し稼働中の部署だけを API が受け付ける。 */
  department_id?: string | null;
  settings?: unknown;
  rules_text?: string;
}

export interface TeamSurfaceBinding {
  team_id: string;
  channel_id: string;
  discord_category_id: string | null;
  subsidiary_id: string | null;
}

export class TeamsRepo {
  constructor(private readonly db: DbQueryable) {}

  async list(): Promise<TeamRow[]> {
    return this.db.query<TeamRow>("SELECT * FROM teams ORDER BY name");
  }

  /** 本社 (null) または指定子会社が所有するチームだけ。 */
  async listForSubsidiary(subsidiaryId: string | null): Promise<TeamRow[]> {
    return this.db.query<TeamRow>("SELECT * FROM teams WHERE subsidiary_id IS NOT DISTINCT FROM ? ORDER BY name", [subsidiaryId]);
  }

  /**
   * 一時停止中でないチームだけ。 定時 fanout の対象列挙に使う。
   * @implements spec/feature/teams.md §4.5
   */
  async listActive(): Promise<TeamRow[]> {
    return this.db.query<TeamRow>("SELECT * FROM teams WHERE suspended_at IS NULL ORDER BY name");
  }

  async listActiveForSubsidiary(subsidiaryId: string | null): Promise<TeamRow[]> {
    return this.db.query<TeamRow>(
      "SELECT * FROM teams WHERE subsidiary_id IS NOT DISTINCT FROM ? AND suspended_at IS NULL ORDER BY name",
      [subsidiaryId],
    );
  }

  /**
   * 一時停止 / 再開。 既に同じ状態なら何もしない (冪等)。
   * 戻り値は更新後の行。 チームが無ければ null。
   */
  async setSuspended(id: string, suspended: boolean): Promise<TeamRow | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const row = await findTeam(tx, id);
      if (!row) return null;
      const alreadySuspended = row.suspended_at !== null;
      if (alreadySuspended === suspended) return row;
      const now = Date.now();
      await tx.exec("UPDATE teams SET suspended_at = ?, updated_at = ? WHERE id = ?", [suspended ? now : null, now, id]);
      return findTeam(tx, id);
    });
  }

  async find(id: string): Promise<TeamRow | null> {
    return findTeam(this.db, id);
  }

  async findByIdOrSlug(value: string): Promise<TeamRow | null> {
    return queryOne<TeamRow>(this.db, "SELECT * FROM teams WHERE id = ? OR slug = ? LIMIT 1", [value, value]);
  }

  async create(input: TeamWriteInput): Promise<TeamRow> {
    const now = Date.now();
    const id = `team_${randomUUID().replace(/-/g, "")}`;
    return inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`
        INSERT INTO teams(id, name, slug, subsidiary_id, department_id, settings_json, rules_text, created_at, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
      `, [
        id,
        input.name,
        input.slug,
        input.subsidiary_id ?? null,
        input.department_id ?? null,
        JSON.stringify(input.settings ?? {}),
        input.rules_text ?? "",
        now,
        now,
      ]);
      return (await findTeam(tx, id))!;
    });
  }

  async patch(id: string, input: Partial<TeamWriteInput>): Promise<TeamRow | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const row = await findTeam(tx, id);
      if (!row) return null;
      await tx.exec(`
        UPDATE teams
        SET name = ?, slug = ?, department_id = ?, settings_json = ?, rules_text = ?, updated_at = ?
        WHERE id = ?
      `, [
        input.name ?? row.name,
        input.slug ?? row.slug,
        input.department_id === undefined ? row.department_id ?? null : input.department_id,
        input.settings === undefined ? row.settings_json : JSON.stringify(input.settings),
        input.rules_text ?? row.rules_text,
        Date.now(),
        id,
      ]);
      return findTeam(tx, id);
    });
  }

  async setRepos(id: string, repos: readonly string[]): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec("DELETE FROM team_repos WHERE team_id = ?", [id]);
      for (const repo of repos) await tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", [id, repo]);
    });
  }

  async repos(id: string): Promise<string[]> {
    const rows = await this.db.query<{ repo_origin: string }>(
      "SELECT repo_origin FROM team_repos WHERE team_id = ? ORDER BY repo_origin",
      [id],
    );
    return rows.map((row) => row.repo_origin);
  }

  /** 全チームの repo 割当を一括で返す (project registry の所属表示用)。 */
  async listRepoAssignments(): Promise<Array<{ team_id: string; repo_origin: string }>> {
    return this.db.query<{ team_id: string; repo_origin: string }>(
      "SELECT team_id, repo_origin FROM team_repos ORDER BY team_id",
    );
  }

  /** repo_origin の所属チーム集合を置き換える (空配列で無所属)。 */
  async assignRepoToTeams(repoOrigin: string, teamIds: readonly string[]): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec("DELETE FROM team_repos WHERE lower(repo_origin) = lower(?)", [repoOrigin]);
      for (const teamId of new Set(teamIds)) {
        await tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", [teamId, repoOrigin]);
      }
    });
  }

  /** repo origin の編集時に、既存の所属を新しい origin へ原子的に引き継ぐ。 */
  async moveRepoAssignment(fromOrigin: string, toOrigin: string): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      const current = await tx.query<{ team_id: string }>(
        "SELECT DISTINCT team_id FROM team_repos WHERE lower(repo_origin) IN (lower(?), lower(?))",
        [fromOrigin, toOrigin],
      );
      await tx.exec("DELETE FROM team_repos WHERE lower(repo_origin) IN (lower(?), lower(?))", [fromOrigin, toOrigin]);
      for (const row of current) {
        await tx.exec("INSERT INTO team_repos(team_id, repo_origin) VALUES (?, ?)", [row.team_id, toOrigin]);
      }
    });
  }

  async forRepo(repoOrigin: string, subsidiaryId: string | null = null): Promise<TeamRow[]> {
    return this.db.query<TeamRow>(`
      SELECT teams.*
      FROM teams
      JOIN team_repos ON team_repos.team_id = teams.id
      WHERE lower(team_repos.repo_origin) = lower(?)
        AND teams.subsidiary_id IS NOT DISTINCT FROM ?
      ORDER BY teams.name
    `, [repoOrigin, subsidiaryId]);
  }

  /**
   * Discord のカテゴリ id からチームを引く。 spawn がチャンネル起点でチームを
   * 決めるときの入口 (spec/feature/teams.md §2)。
   */
  async findByDiscordCategoryId(categoryId: string): Promise<TeamRow | null> {
    if (!categoryId) return null;
    return queryOne<TeamRow>(this.db, "SELECT * FROM teams WHERE discord_category_id = ? LIMIT 1", [categoryId]);
  }

  /**
   * チーム面 (team_surfaces) の channel_id からチームを引く。 カテゴリ配下でなく
   * 面そのもので spawn された場合に使う。
   */
  async findBySurfaceChannelId(channelId: string): Promise<TeamRow | null> {
    if (!channelId) return null;
    return queryOne<TeamRow>(this.db, `
      SELECT teams.*
      FROM teams
      JOIN team_surfaces ON team_surfaces.team_id = teams.id
      WHERE team_surfaces.channel_id = ?
      LIMIT 1
    `, [channelId]);
  }

  async surfaceChannelId(teamId: string, surface: string): Promise<string | null> {
    const row = await queryOne<{ channel_id: string }>(
      this.db,
      "SELECT channel_id FROM team_surfaces WHERE team_id = ? AND surface = ?",
      [teamId, surface],
    );
    return row?.channel_id ?? null;
  }

  /** 同じ channel が他チーム・他の面に登録されていないことを確かめる。 */
  async hasExclusiveSurfaceChannel(teamId: string, surface: string, channelId: string): Promise<boolean> {
    const rows = await this.db.query<{ team_id: string; surface: string }>(
      "SELECT team_id, surface FROM team_surfaces WHERE channel_id = ? LIMIT 2", [channelId],
    );
    return rows.length === 1 && rows[0]?.team_id === teamId && rows[0]?.surface === surface;
  }

  /** ある種類の面 (surface) を持つチームと、 その面の channel・チームのカテゴリ・所有会社の一覧。 */
  async listSurfaceBindings(surface: string): Promise<TeamSurfaceBinding[]> {
    return this.db.query<TeamSurfaceBinding>(`
      SELECT team_surfaces.team_id, team_surfaces.channel_id, teams.discord_category_id, teams.subsidiary_id
      FROM team_surfaces
      JOIN teams ON teams.id = team_surfaces.team_id
      WHERE team_surfaces.surface = ?
      ORDER BY team_surfaces.team_id
    `, [surface]);
  }

  /** dedupe_key を初回だけ記録する。true = 初回 (投稿してよい)、false = 既出 (skip)。 */
  async claimAuditPost(dedupeKey: string, teamId: string): Promise<boolean> {
    const result = await this.db.exec(
      "INSERT INTO team_audit_posts(dedupe_key, team_id, posted_at) VALUES (?, ?, ?) ON CONFLICT(dedupe_key) DO NOTHING",
      [dedupeKey, teamId, Date.now()],
    );
    return result.changes > 0;
  }
}

function findTeam(db: DbQueryable, id: string): Promise<TeamRow | null> {
  return queryOne<TeamRow>(db, "SELECT * FROM teams WHERE id = ?", [id]);
}
