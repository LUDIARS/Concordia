/**
 * 拠点へ渡せる設定を、本社 DB から最小権限で組み立てる。
 *
 * 部署外の Discord 設定は値を読まない。拠点侵害時の露出範囲を担当 guild に閉じるため、
 * allowlist 以外を後から除外する方式にはしない。
 */

import type { DbQueryable } from "../db/port/types.js";
import type { FederationConfigSnapshot } from "./protocol.js";
import { resolveTemplateForScope } from "../delegation/template-overrides.js";
import type { DelegationTemplateOverrideRow, DelegationTemplateRow } from "../db/delegation-repo.js";

export const FEDERATION_DISCORD_CONFIG_ALLOWLIST = [
  "guild_id",
  "meta_category_id",
  "sessions_category_id",
  "status_category_id",
  "archive_category_id",
  "error_category_id",
  "session_forum_id",
  "test_forum_id",
  "task_workflow_forum_id",
  "activity_channel_id",
  "cost_channel_id",
  "monitor_channel_id",
  "pr_queue_channel_id",
  "error_channel_id",
] as const;

export async function createFederationConfigSnapshot(
  db: DbQueryable,
  departments: readonly string[],
  target: { siteId: string; platform: "win32" | "darwin" | null } = { siteId: "", platform: null },
): Promise<FederationConfigSnapshot> {
  const discord = await readScopedDiscordConfig(db, departments);
  const overridesByTemplate = new Map<string, DelegationTemplateOverrideRow[]>();
  const overrideRows = await db.query<DelegationTemplateOverrideRow>("SELECT * FROM delegation_template_overrides");
  for (const override of overrideRows) {
    const rows = overridesByTemplate.get(override.template_id) ?? [];
    rows.push(override);
    overridesByTemplate.set(override.template_id, rows);
  }
  const templates = (await db.query<DelegationTemplateRow>(
    `SELECT *
     FROM delegation_templates
     ORDER BY sort_order ASC, call_name ASC`,
  )).map((template) => {
    const resolved = resolveTemplateForScope(template, overridesByTemplate.get(template.id) ?? [], {
      platform: target.platform,
      siteId: target.siteId || null,
    });
    return { id: resolved.id, call_name: resolved.call_name, title: resolved.title, target_provider: resolved.target_provider, model: resolved.model };
  });
  return { discord, templates, staff_roles: await readHqStaffRoles(db) };
}

/**
 * 本社の名簿で役職を持つ人だけ (SPEC-FED-STAFF-ROLES)。 名前・メモ・最終アクセスは渡さない。
 * ヒラ社員は拠点の既定と同じなので送らない。
 */
export async function readHqStaffRoles(db: DbQueryable): Promise<NonNullable<FederationConfigSnapshot["staff_roles"]>> {
  const rows = await db.query<{ platform: "discord" | "slack"; platform_user_id: string; role: "manager" | "executive" }>(
    `SELECT platform, platform_user_id, role FROM staff_members
     WHERE role IN ('manager', 'executive') AND platform IN ('discord', 'slack')
     ORDER BY platform, platform_user_id
     LIMIT 1000`,
  );
  return rows.map((row) => ({ platform: row.platform, user_id: row.platform_user_id, role: row.role }));
}

async function readScopedDiscordConfig(
  db: DbQueryable,
  departments: readonly string[],
): Promise<Record<string, string>> {
  if (departments.length === 0) return {};
  // 担当かどうかを先に決め、担当外なら設定の値には触れない。読んでから捨てる形だと
  // 「担当外の設定は値を読まない」という上の約束が実装と食い違い、後から除外を
  // 1 箇所書き忘れただけで部署外の値が snapshot へ流れ込む。
  const [guild] = await db.query<{ value: string }>(`SELECT value FROM discord_config WHERE key = 'guild_id'`);
  if (!guild?.value || !departments.includes(guild.value)) return {};
  const placeholders = FEDERATION_DISCORD_CONFIG_ALLOWLIST.map(() => "?").join(", ");
  const rows = await db.query<{ key: string; value: string }>(
    `SELECT key, value FROM discord_config WHERE key IN (${placeholders})`,
    FEDERATION_DISCORD_CONFIG_ALLOWLIST,
  );
  return Object.fromEntries(rows.map((row) => [row.key, row.value]));
}
