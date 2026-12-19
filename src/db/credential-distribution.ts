/**
 * DB と KVS の資格情報の配り先 (正本。 spec/design/db-port.md §17.2、 spec/feature/kvs-signals.md の SPEC-CC-KVS-CREDENTIALS)。
 *
 * Excubitor は Vault の値をサービスごとの紐付けで env に渡す (Excubitor の spec/feature/vault.md)。 Concordia のどの
 * プロセスに何を紐付けるかをここに 1 つだけ持ち、 運用者の紐付け (移行の I-7) と、 各プロセスの入口の動き (KVS を開くか・
 * イベントを中継するか) をこの表から決める。 必要な分だけを配る:
 * - Postgres: 書くプロセスには `CONCORDIA_DATABASE_URL`、 読むだけのプロセスには `CONCORDIA_DATABASE_READONLY_URL`
 *   (読み取り専用のロール) だけ。 本体とは別の保管庫だけを開くプロセス (観測の受け取り) は、 その保管庫のスキーマだけに
 *   権限のあるロールの URL を同じ名前で紐付ける (`databaseRole`)。 `CONCORDIA_DB_BACKEND` (秘密ではない) は切り替え (C-12) で置く。
 * - KVS: KVS を使うプロセスにだけ `CONCORDIA_KVS`・`CONCORDIA_KVS_URL`。 人ごとのキーの HMAC の鍵 (`CONCORDIA_KVS_HMAC_KEY`) は
 *   相談の受付をする本体にだけ。
 * - 今は読むだけのプロセスは無い (どのサービスも書く)。 読み取り専用のロールは、 写しの検証・毎晩の比較の道具 (移行の C-10・C-11)
 *   のように読むだけのプロセスを足すときに、 その行を `database: "read"` で足して使う。
 * - 表に無いサービスへは配らない。 表に無い資格情報が届いても、 入口で env から外して使わない (process-credentials.ts)。
 *
 * 別の保管庫を開くプロセスの一覧 (side-stores.ts の `processes`) と excubitor.catalog.yaml の Concordia のサービスを、
 * この表が漏れなく含むことをテストで確かめる。
 *
 * SRP: 配り先の表 (純粋なデータ) と、 そこから引く関数だけ。
 */
import { DB_BACKEND_ENV } from "./db-target.js";
import { DB_READONLY_URL_ENV, DB_URL_ENV, KVS_HMAC_KEY_ENV, KVS_URL_ENV } from "./process-credentials.js";
import { WIDGET_CALLER_TOKEN_ENV } from "../shared/widget-caller-token.js";

export const KVS_SWITCH_ENV_NAME = "CONCORDIA_KVS";

/** プロセスの間のイベントの中継 (src/kvs/event-relay.ts)。 */
export type EventRelayRole = "publish" | "subscribe" | "none";

export interface CredentialGrant {
  /** Excubitor の code (catalog に無いものは、 手で別に起こすときの code)。 */
  readonly code: string;
  /** 入口のファイル。 */
  readonly entry: string;
  /** excubitor.catalog.yaml に載っているか。 */
  readonly inCatalog: boolean;
  /** Postgres の資格情報。 */
  readonly database: "write" | "read" | "none";
  /** 紐付けるロール (運用者向けの説明)。 */
  readonly databaseRole: string;
  /** KVS を使うか。 */
  readonly kvs: boolean;
  /** 人ごとのキーの HMAC の鍵を持つか。 */
  readonly kvsHmacKey: boolean;
  /** イベントの中継の役。 */
  readonly eventRelay: EventRelayRole;
  /** Codex の枠のプロセスをまたぐ写しを使うか。 */
  readonly codexRateCache: boolean;
  /** セッションの presence を KVS へ書くか (heartbeat を受けるプロセス)。 */
  readonly sessionPresence: boolean;
  /** 本人のウィジェット入口の呼び出し元トークン (`CONCORDIA_WIDGET_CALLER_TOKEN`) を持つか。 */
  readonly widgetCallerToken: boolean;
  readonly use: string;
}

const MAIN_ROLE = "本体の DB と 4 つの別の保管庫のスキーマを読み書きできるロール";

export const CREDENTIAL_DISTRIBUTION: readonly CredentialGrant[] = Object.freeze([
  {
    code: "concordia",
    entry: "src/server.ts",
    inCatalog: true,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: true,
    kvsHmacKey: true,
    eventRelay: "subscribe",
    codexRateCache: true,
    sessionPresence: true,
    widgetCallerToken: true,
    use: "本体。 heartbeat・相談の受付・WS・別の保管庫の掃除と人単位の削除・本人のウィジェット入口 (/v1/owner-entry/*)。 worker のイベントを受けて自分の購読側へ渡す",
  },
  {
    code: "concordia-control",
    entry: "src/control-worker.ts",
    inCatalog: true,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: false,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: false,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "OS 制御の待ち行列 (control_jobs) の consumer。 KVS の要る仕事は無い",
  },
  {
    code: "concordia-cost",
    entry: "src/cost-worker.ts",
    inCatalog: true,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: true,
    kvsHmacKey: false,
    eventRelay: "publish",
    codexRateCache: true,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "費用の見本取り。 Codex の枠の写しを使い、 イベントを本体へ中継する",
  },
  {
    code: "concordia-workflow",
    entry: "src/workflow-worker.ts",
    inCatalog: false,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: true,
    kvsHmacKey: false,
    eventRelay: "publish",
    codexRateCache: true,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "委託の待ち行列の consumer (別に起こすとき)。 委託の run の変化などを本体へ中継する",
  },
  {
    code: "concordia-chat",
    entry: "src/chat-worker.ts",
    inCatalog: false,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: true,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: true,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "Discord・Slack の中継 (別に起こすとき)。 イベントは本体の WS から受けるので中継しない (2 本の道で同じイベントを受けない)",
  },
  {
    code: "concordia-glab-unity-hub",
    entry: "src/glab-unity-hub-worker.ts",
    inCatalog: true,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: false,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: false,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "GLab-UnityHub の受け口 (本体の DB の設定と GLab の保管庫)",
  },
  {
    code: "concordia-knowledge",
    entry: "src/knowledge-flow/local-worker.ts",
    inCatalog: true,
    database: "write",
    databaseRole: MAIN_ROLE,
    kvs: false,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: false,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "ナレッジフローのワーカー (記事の台帳を読み書きする)",
  },
  {
    code: "concordia-cloud-artifact",
    entry: "src/cloud-work/artifact-ingress-server.ts",
    inCatalog: true,
    database: "write",
    databaseRole: "観測の保管庫のスキーマ (cc_cloud_observation) だけを読み書きできるロール",
    kvs: false,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: false,
    sessionPresence: false,
    widgetCallerToken: false,
    use: "クラウドからの観測の受け取り (別サービス)。 本体の DB は開かない",
  },
  {
    code: "concordia-widget-bridge",
    entry: "tools/widget-bridge.mjs",
    inCatalog: true,
    database: "none",
    databaseRole: "なし (DB を開かない)",
    kvs: false,
    kvsHmacKey: false,
    eventRelay: "none",
    codexRateCache: false,
    sessionPresence: false,
    widgetCallerToken: true,
    use: "本人の iPhone ウィジェット向けブリッジ (SPEC-COST-WIDGET-BRIDGE)。 CONCORDIA_WIDGET_CALLER_TOKEN のみを持ち、 DB・KVS の資格情報は届いても入口で捨てる",
  },
] satisfies CredentialGrant[]);

/** code の配り先。 表に無ければ null。 */
export function credentialGrant(code: string): CredentialGrant | null {
  return CREDENTIAL_DISTRIBUTION.find((grant) => grant.code === code) ?? null;
}

/** code の配り先。 表に無ければ止める (入口の書き間違い)。 */
export function requireCredentialGrant(code: string): CredentialGrant {
  const grant = credentialGrant(code);
  if (!grant) throw new TypeError(`unknown Concordia process for credentials: ${code}`);
  return grant;
}

/** そのサービスに紐付ける env の名前 (運用者の紐付けの一覧。 値は持たない)。 */
export function boundEnvNames(grant: CredentialGrant): string[] {
  const names: string[] = [];
  if (grant.database !== "none") names.push(DB_BACKEND_ENV, grant.database === "write" ? DB_URL_ENV : DB_READONLY_URL_ENV);
  if (grant.kvs) names.push(KVS_SWITCH_ENV_NAME, KVS_URL_ENV);
  if (grant.kvsHmacKey) names.push(KVS_HMAC_KEY_ENV);
  if (grant.widgetCallerToken) names.push(WIDGET_CALLER_TOKEN_ENV);
  return names;
}
