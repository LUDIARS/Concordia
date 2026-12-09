/**
 * 連合リンクの設定読み込み (env)。既定は両ロールとも OFF (opt-in)。
 *
 * 信頼境界 (spec/plan/multi-site-federation.md Phase 0):
 * - 連合 listener は /v1 HTTP サーバとは別ポート・別 origin。既定 OFF。
 * - port は明示必須 (暗黙の既定 port で外部面を立てない。port の正本は
 *   Excubitor catalog — 運用登録してから有効化する)。
 * - 拠点間は tailnet (WireGuard) を正とし、平文 ws:// は loopback / tailnet IP 宛てだけ許す
 *   (transport-policy.ts)。本社 listener も既定で loopback / tailnet 以外の接続元を切る。
 */

export interface FederationEnv {
  /** 本社ロール: 連合 listener を立てるか (CONCORDIA_FEDERATION_LISTEN=1)。 */
  listenEnabled: boolean;
  listenHost: string;
  /** listener port。listenEnabled のとき必須 (未指定は起動時エラー)。 */
  listenPort: number | null;
  /** 拠点ロール: 接続先本社 URL (wss://…)。未設定なら拠点クライアントは起動しない。 */
  hqUrl: string | null;
  siteId: string | null;
  siteToken: string | null;
  /** 拠点別 outbox の上限行数 (超過は最古から破棄)。 */
  outboxMaxRows: number;
  /** outbox エントリの TTL 秒 (超過は破棄)。 */
  outboxTtlSec: number;
  /**
   * 本社 listener の接続元制限 (loopback / tailnet のみ、CC-FED-T2) を外す
   * (CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE=1)。TLS 前段 (逆プロキシ) が非 loopback・非 tailnet の
   * アドレスから繋いでくる構成のための逃げ道。
   */
  allowAnyRemote: boolean;
  /**
   * 組織が置く専用ランナーとして扱う拠点 ID (CONCORDIA_FEDERATION_DEDICATED_RUNNERS、 カンマ区切り)。
   * ランナーの `org-dedicated` の申告はここに載っている拠点だけ認める (SPEC-FED-TASK-ASSIGN、 CC-TASK-INV-06)。
   */
  dedicatedRunnerIds?: readonly string[];
}

const DEFAULT_OUTBOX_MAX_ROWS = 10_000;
const DEFAULT_OUTBOX_TTL_SEC = 7 * 24 * 60 * 60;

function readPositiveInt(value: string | undefined, fallback: number): number {
  const n = Number(value);
  return Number.isInteger(n) && n > 0 ? n : fallback;
}

export interface ReadFederationEnvOptions {
  /** DB と組み合わせる場合、port 必須判定は DB → env の解決後に呼び元で行う。 */
  deferListenerPortValidation?: boolean;
}

export function readFederationEnv(
  env: NodeJS.ProcessEnv = process.env,
  options: ReadFederationEnvOptions = {},
): FederationEnv {
  const listenEnabled = env.CONCORDIA_FEDERATION_LISTEN === "1";
  const portRaw = Number(env.CONCORDIA_FEDERATION_LISTEN_PORT);
  const listenPort = Number.isInteger(portRaw) && portRaw > 0 && portRaw < 65536 ? portRaw : null;
  if (!options.deferListenerPortValidation && listenEnabled && listenPort === null) {
    throw new Error(
      "CONCORDIA_FEDERATION_LISTEN=1 requires CONCORDIA_FEDERATION_LISTEN_PORT (no implicit default port)",
    );
  }
  return {
    listenEnabled,
    listenHost: env.CONCORDIA_FEDERATION_LISTEN_HOST?.trim() || "127.0.0.1",
    listenPort,
    hqUrl: env.CONCORDIA_FEDERATION_HQ_URL?.trim() || null,
    siteId: env.CONCORDIA_FEDERATION_SITE_ID?.trim() || null,
    siteToken: env.CONCORDIA_FEDERATION_SITE_TOKEN?.trim() || null,
    outboxMaxRows: readPositiveInt(env.CONCORDIA_FEDERATION_OUTBOX_MAX, DEFAULT_OUTBOX_MAX_ROWS),
    outboxTtlSec: readPositiveInt(env.CONCORDIA_FEDERATION_OUTBOX_TTL_SEC, DEFAULT_OUTBOX_TTL_SEC),
    allowAnyRemote: env.CONCORDIA_FEDERATION_ALLOW_ANY_REMOTE === "1",
    dedicatedRunnerIds: (env.CONCORDIA_FEDERATION_DEDICATED_RUNNERS ?? "")
      .split(",")
      .map((value) => value.trim())
      .filter((value) => value.length > 0),
  };
}
