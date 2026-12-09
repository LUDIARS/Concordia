/**
 * Discord 接続設定の解決・保存・状態取得 (slack/config.ts と対の構成)。
 *
 * 設定の出所は 2 系統:
 *   - DB (discord_config): サービス内 (Web UI / API) から設定。 **優先**。
 *   - env (CONCORDIA_DISCORD_*): 初期 bootstrap / フォールバック。
 * フィールド単位で「DB にあれば DB、 無ければ env」で解決する。
 *
 * すべての UI 設定値を secret-box で暗号化して DB に保存する。
 * status (GET) では token 値そのものは返さず set 済みかだけを返す (redaction)。
 *
 * 注意: discord_config テーブルは channel/category id 等 (src/discord/config.ts) と
 * 共有しているため、 接続設定のキーは衝突回避で `conn_` prefix を付ける。
 */

import type { DiscordConfigOps, DiscordConfigRepo } from "../db/discord-repo.js";
import type { SecretBox } from "../shared/secret-box.js";
import { isEncrypted } from "../shared/secret-box.js";
import { readDiscordEnv, type DiscordEnv } from "./types.js";

// discord_config の DB キー (channel/category id と衝突しないよう conn_ prefix)。
const K_ENABLED = "conn_enabled";
const K_TOKEN = "conn_token_enc";
const K_GUILD = "conn_guild_id";
const K_APP = "conn_application_id";
const K_PERMISSION_REQUESTS = "conn_permission_requests_enabled";
const K_MESSAGE_OPTIMIZATION = "conn_message_optimization_enabled";

type FieldSource = "db" | "env" | "none" | "default";

export interface DiscordConfigStatus {
  enabled: boolean;
  guild_id: string | null;
  application_id: string | null;
  permission_requests_enabled: boolean;
  message_optimization_enabled: boolean;
  /** token は値を返さず set 済みかだけ (redaction). */
  token_set: boolean;
  /** 各フィールドの出所 (UI で「env 由来」等を示すため). */
  source: {
    enabled: FieldSource;
    guild_id: FieldSource;
    application_id: FieldSource;
    permission_requests_enabled: FieldSource;
    message_optimization_enabled: FieldSource;
    token: FieldSource;
  };
}

/** 設定更新の patch. undefined=据え置き / 空文字=クリア(env へフォールバック) / 値=設定. */
export interface DiscordConfigPatch {
  enabled?: boolean;
  guildId?: string | null;
  applicationId?: string | null;
  token?: string | null;
  permissionRequestsEnabled?: boolean;
  messageOptimizationEnabled?: boolean;
}

/** DB 値を復号する。旧平文は読出し時に暗号化して移行する (書き戻しは読み出しを待たせない。 平文のままなら書き戻す)。 */
function decryptStored(repo: DiscordConfigRepo, box: SecretBox, key: string): string | null {
  const stored = repo.get(key);
  if (stored === null) return null;
  if (!isEncrypted(stored)) {
    void repo.compareAndSwap(key, stored, box.encrypt(stored)).catch(() => undefined);
    return stored;
  }
  try {
    return box.decrypt(stored);
  } catch {
    throw new Error(`cannot decrypt persisted Discord setting: ${key}`);
  }
}

/**
 * 設定 UI から書かれた Discord 設定を読む。
 *
 * 設定 API は Discord store の値を種類を問わず暗号化して保存するため
 * (`settings/db-bindings.ts` の writeDiscord)、 チャンネル ID のような非秘密の値も
 * 暗号文で残る。 配送側がそのまま使うと暗号文を ID として Discord に投げてしまい、
 * 404 を「チャンネルが無い / 権限が無い」と読み違える。
 *
 * bot 自身が書いた行は平文なので、 暗号文のときだけ解いてそのまま返す。
 * `decryptStored` と違い平文を暗号化して書き戻さない — 同じ行を平文のまま読む
 * 利用者が他にいるため、 読み出しが保存形式を変えてはいけない。
 * 解けない値は未設定として扱う。 壊れた ID で投稿を試みるより送らない方が安全。
 */
export function readDiscordSetting(repo: DiscordConfigRepo, box: SecretBox, key: string): string | null {
  const stored = repo.get(key);
  if (!stored) return null;
  if (!isEncrypted(stored)) return stored;
  try {
    return box.decrypt(stored) || null;
  } catch {
    return null;
  }
}

/**
 * 実効設定を解決する (bot 起動に渡す形)。 DB 優先、 未設定は env フォールバック。
 */
export function resolveDiscordConfig(
  repo: DiscordConfigRepo,
  box: SecretBox,
  env: NodeJS.ProcessEnv = process.env,
): DiscordEnv {
  const base = readDiscordEnv(env);
  const dbEnabled = decryptStored(repo, box, K_ENABLED);
  const dbGuild = decryptStored(repo, box, K_GUILD);
  const dbApp = decryptStored(repo, box, K_APP);
  const dbPermissionRequests = decryptStored(repo, box, K_PERMISSION_REQUESTS);
  const dbMessageOptimization = decryptStored(repo, box, K_MESSAGE_OPTIMIZATION);
  const dbToken = decryptStored(repo, box, K_TOKEN);
  return {
    enabled: dbEnabled !== null ? dbEnabled === "1" : base.enabled,
    token: dbToken ?? base.token,
    guildId: dbGuild ?? base.guildId,
    applicationId: dbApp ?? base.applicationId,
    permissionRequestsEnabled: dbPermissionRequests !== null
      ? dbPermissionRequests === "1"
      : base.permissionRequestsEnabled,
    messageOptimizationEnabled: dbMessageOptimization !== null
      ? dbMessageOptimization === "1"
      : base.messageOptimizationEnabled,
    // Phase 1 feature flag is intentionally env-only. It controls a Discord layout
    // migration and must not be toggled accidentally from the ordinary connection UI.
    forumMode: base.forumMode,
  };
}

/**
 * 設定を更新する。全値を暗号化して保存。空文字指定は DB キー削除 (= env へ戻す)。
 */
export function setDiscordConfig(
  repo: DiscordConfigRepo,
  box: SecretBox,
  patch: DiscordConfigPatch,
): Promise<void> {
  // patch のキーをまとめて 1 つのトランザクションで書く (半分だけ書かれた設定を残さない)。
  return repo.transaction(async (ops) => {
    if (patch.enabled !== undefined) {
      await ops.set(K_ENABLED, box.encrypt(patch.enabled ? "1" : "0"));
    }
    if (patch.permissionRequestsEnabled !== undefined) {
      await ops.set(K_PERMISSION_REQUESTS, box.encrypt(patch.permissionRequestsEnabled ? "1" : "0"));
    }
    if (patch.messageOptimizationEnabled !== undefined) {
      await ops.set(K_MESSAGE_OPTIMIZATION, box.encrypt(patch.messageOptimizationEnabled ? "1" : "0"));
    }
    await applyStringField(ops, box, K_GUILD, patch.guildId);
    await applyStringField(ops, box, K_APP, patch.applicationId);
    await applySecretField(ops, box, K_TOKEN, patch.token);
  });
}

async function applyStringField(repo: DiscordConfigOps, box: SecretBox, key: string, value: string | null | undefined): Promise<void> {
  if (value === undefined) return;
  const v = value?.trim() ?? "";
  if (v) await repo.set(key, box.encrypt(v));
  else await repo.delete(key);
}

async function applySecretField(
  repo: DiscordConfigOps,
  box: SecretBox,
  key: string,
  value: string | null | undefined,
): Promise<void> {
  if (value === undefined) return;
  const v = value?.trim() ?? "";
  if (v) await repo.set(key, box.encrypt(v));
  else await repo.delete(key);
}

/** redact 済み状態 (GET 用)。 token 値は返さない。 */
export function discordConfigStatus(
  repo: DiscordConfigRepo,
  box: SecretBox,
  env: NodeJS.ProcessEnv = process.env,
): DiscordConfigStatus {
  const base = readDiscordEnv(env);
  const resolved = resolveDiscordConfig(repo, box, env);
  const src = (dbVal: string | null, envVal: unknown): FieldSource =>
    dbVal !== null ? "db" : envVal ? "env" : "none";
  const boolSrc = (dbVal: string | null, envVal: string | undefined, fallback: boolean): FieldSource => {
    if (dbVal !== null) return "db";
    if (envVal !== undefined && envVal.trim() !== "") return "env";
    return fallback ? "default" : "none";
  };
  return {
    enabled: resolved.enabled,
    guild_id: resolved.guildId,
    application_id: resolved.applicationId,
    permission_requests_enabled: resolved.permissionRequestsEnabled,
    message_optimization_enabled: resolved.messageOptimizationEnabled,
    token_set: !!resolved.token,
    source: {
      enabled: repo.get(K_ENABLED) !== null ? "db" : base.enabled ? "env" : "none",
      guild_id: src(repo.get(K_GUILD), base.guildId),
      application_id: src(repo.get(K_APP), base.applicationId),
      permission_requests_enabled: boolSrc(
        repo.get(K_PERMISSION_REQUESTS),
        env.CONCORDIA_DISCORD_PERMISSION_REQUESTS_ENABLED,
        false,
      ),
      message_optimization_enabled: boolSrc(
        repo.get(K_MESSAGE_OPTIMIZATION),
        env.CONCORDIA_DISCORD_MESSAGE_OPTIMIZATION_ENABLED,
        true,
      ),
      token: src(repo.get(K_TOKEN), base.token),
    },
  };
}
