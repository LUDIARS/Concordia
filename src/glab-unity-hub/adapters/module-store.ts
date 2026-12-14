/**
 * Hub のモジュール DB を、 Hub worker 以外のプロセス (Bot の `/glab-unity-token`、
 * backend の GitHub webhook) から開く入口。
 *
 * 開くのは設定が揃っているときだけ (guild id が無ければトークンは発行できない)。
 * 1 プロセス 1 接続を使い回す。
 *
 * @implements spec/feature/glab-unity-hub.md §1 / §4d (GUH-STORE)
 */

import { GlabUnityTokenService } from "../application/token-service.js";
import { pullRequestForSpecDraft } from "../domain/spec-draft.js";
import { loadGlabUnityHubConfig, type GlabUnityHubConfig } from "./hub-config.js";
import { createChildLogger } from "../../shared/logger.js";
import { openGlabUnityHubDb, SqliteGlabUnityStore } from "./sqlite-store.js";

const log = createChildLogger("glab-unity-hub-store");

let shared: { path: string; store: Promise<SqliteGlabUnityStore> } | null = null;

/** モジュール DB を口で開く (1 プロセス 1 接続。 開けなければ次の呼び出しで開き直す)。 */
export function sharedGlabUnityStore(config: Pick<GlabUnityHubConfig, "dbPath">): Promise<SqliteGlabUnityStore> {
  if (shared && shared.path === config.dbPath) return shared.store;
  const entry: { path: string; store: Promise<SqliteGlabUnityStore> } = {
    path: config.dbPath,
    store: openGlabUnityHubDb(config.dbPath).then(
      (db) => new SqliteGlabUnityStore(db, { onAuditError: (message) => log.warn(message) }),
      (error: unknown) => {
        if (shared === entry) shared = null;
        throw error;
      },
    ),
  };
  shared = entry;
  return entry.store;
}

/** `/glab-unity-token` が使う use case。 GLab の guild id が未設定なら null (コマンドは案内だけ返す)。 */
export async function createGlabUnityTokenService(given?: GlabUnityHubConfig): Promise<GlabUnityTokenService | null> {
  const config = given ?? await loadGlabUnityHubConfig();
  if (!config.guildId) return null;
  const store = await sharedGlabUnityStore(config);
  return new GlabUnityTokenService({ store, audit: store, clock: { now: () => new Date() }, glabGuildId: config.guildId });
}

/**
 * 署名検証済みの GitHub `pull_request` webhook を受けて、 仕様下書きのジョブを積む
 * (src/api/github.ts の受け口から呼ぶ)。 対象外の repo / action なら何もしない。
 * 積んだら true。 ジョブの処理は Hub worker が行う。
 */
export async function enqueueGlabSpecDraft(
  claimedRepo: string,
  payload: unknown,
  loadConfig: () => GlabUnityHubConfig | Promise<GlabUnityHubConfig> = () => loadGlabUnityHubConfig(),
): Promise<boolean> {
  const config = await loadConfig();
  if (config.specRepos.length === 0) return false;
  const event = pullRequestForSpecDraft(claimedRepo, payload, config.specRepos);
  if (!event) return false;
  return (await sharedGlabUnityStore(config)).enqueueJob(event, new Date().toISOString());
}

/** テスト用: 共有接続を閉じて捨てる。 */
export async function resetSharedGlabUnityStore(): Promise<void> {
  const current = shared;
  shared = null;
  await (await current?.store.catch(() => null))?.close();
}
