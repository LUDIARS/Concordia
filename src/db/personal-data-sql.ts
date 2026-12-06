/**
 * 個人データの消去・書き出しで共有する SQL 片と、 inject source の照合 (純関数)。
 *
 * SRP: ID の検証・source の照合・「消した印」の SQL 片だけ。 どの表をいつ消すかは各 repo。
 */

import type Database from "better-sqlite3";

export type PersonPlatform = "discord" | "slack" | "github";

/** Discord の snowflake / Slack の user ID。LIKE のワイルドカードを含まないことをここで保証する。 */
const PLATFORM_ID = /^[A-Za-z0-9]{1,64}$/;
/** GitHub の login (英数字とハイフン、 39 文字まで)。 LIKE のワイルドカードは含まない。 */
const GITHUB_LOGIN = /^[A-Za-z0-9-]{1,39}$/;

export function isPlatformId(value: string): boolean {
  return PLATFORM_ID.test(value);
}

/** platform ごとの ID 形式を満たすか。 */
export function isPersonId(platform: PersonPlatform, value: string): boolean {
  return platform === "github" ? GITHUB_LOGIN.test(value) : PLATFORM_ID.test(value);
}

export function assertPlatformId(label: string, value: string): void {
  if (!isPlatformId(value)) throw new Error(`invalid ${label}: must be 1-64 alphanumerics`);
}

export function assertPersonId(platform: PersonPlatform, value: string): void {
  if (!isPersonId(platform, value)) throw new Error(`invalid user id for ${platform}`);
}

export const REDACTED_SOURCE_DELETED = "source_deleted";
export const REDACTED_RETENTION = "retention_expired";
export const REDACTED_PERSON_ERASED = "person_erased";

/** 壊れた JSON を {} として扱う SQL 片。 */
export function jsonOrEmpty(column: string): string {
  return `CASE WHEN json_valid(${column}) THEN ${column} ELSE '{}' END`;
}

/**
 * metadata (JSON 文字列) に消した理由と時刻を足す SQL 片。 バインドは (理由, 時刻) の順。
 * 既に印がある行は最初の理由と時刻を保つ (再実行で「いつ消したか」を書き換えない)。
 * `removePaths` に渡した JSON パス (固定値だけ) は消す (人単位の削除で platform の ID を落とす)。
 */
export function markRedacted(column: string, removePaths: readonly string[] = []): string {
  const base = jsonOrEmpty(column);
  const stripped = removePaths.length > 0 ? `json_remove(${base}, ${removePaths.map((path) => `'${path}'`).join(", ")})` : base;
  return `json_set(${stripped},
    '$.redacted', COALESCE(json_extract(${base}, '$.redacted'), ?),
    '$.redacted_at', COALESCE(json_extract(${base}, '$.redacted_at'), ?))`;
}

export function parseJson(text: unknown): Record<string, unknown> | null {
  if (typeof text !== "string") return null;
  try {
    const value = JSON.parse(text) as unknown;
    return value && typeof value === "object" && !Array.isArray(value) ? value as Record<string, unknown> : null;
  } catch {
    return null;
  }
}

/**
 * inject の source が、 消された Discord の発言のどれかを指すか。 形式は 2 つ:
 * - 本社の受付: `discord:<uid>:<channel>:<message>` (チャンネルまで一致させる)
 * - 拠点から転送された発言: `discord:<uid>:<message>` (src/federation/remote-session-site.ts)。
 *   snowflake は全体で一意なので、 メッセージ ID だけで照合する。
 */
export function sourceMatchesDiscordMessage(source: unknown, channelId: string, messageIds: ReadonlySet<string>): boolean {
  if (typeof source !== "string") return false;
  const parts = source.split(":");
  if (parts[0] !== "discord") return false;
  if (parts.length === 4) return parts[2] === channelId && messageIds.has(parts[3] ?? "");
  if (parts.length === 3) return messageIds.has(parts[2] ?? "");
  return false;
}

/** inject の source がその人の発言か (`<platform>:<uid>` または `<platform>:<uid>:...`)。 */
export function sourceIsPerson(source: unknown, platform: PersonPlatform, userId: string): boolean {
  if (typeof source !== "string") return false;
  const prefix = `${platform}:${userId}`;
  return source === prefix || source.startsWith(`${prefix}:`);
}

/** 遅延作成の表 (knowledge_search_requests など) があるか。 */
export function tableExists(db: Database.Database, table: string): boolean {
  return db.prepare(`SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?`).get(table) !== undefined;
}

export function changes(result: Database.RunResult): number {
  return Number(result.changes ?? 0);
}
