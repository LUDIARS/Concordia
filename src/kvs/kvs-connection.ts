/**
 * KVS (Garnet) への接続 (spec/feature/kvs-signals.md の SPEC-CC-KVS-TARGET)。 driver (ioredis) は KVS を使うときだけ読み込む
 * (`CONCORDIA_KVS=on`。 使わないプロセスは ioredis を読み込まない)。
 *
 * - Garnet は `concordia` ユーザーにも INFO を断るので、 ready check を切る (Excubitor の garnet-app)。
 * - KVS は速さと通知だけに使う。 落ちているときにコマンドを溜めて待たせない (offline queue を切り、 1 回の再送で諦め、
 *   2 秒で打ち切る)。 失敗は呼ぶ側 (concordia-kvs.ts) が受けて、 正本 (DB) だけで動き続ける。
 * - 接続し直すときの間隔は最大 5 秒。
 * - 誤りの文に URL (パスワード) を出さない。 接続の 'error' の中身は捨てて、 状態だけを伝える。
 *
 * SRP: 接続を作って閉じることだけ。
 */
import type { KvsClient, KvsSubscriber } from "./kvs-port.js";
import type { KvsTarget } from "./kvs-target.js";

const COMMAND_TIMEOUT_MS = 2_000;
const CONNECT_TIMEOUT_MS = 5_000;
const MAX_RECONNECT_DELAY_MS = 5_000;
/** 読み込む driver の名前。 型の解決をさせない (KVS を使わない環境に driver が無くても型の検査を通す)。 */
const DRIVER_MODULE = "ioredis";

export type KvsRole = "client" | "subscriber";
export type KvsConnectionState = "ready" | "down";

/** ioredis の接続の形のうち、 ここで使う所。 */
export interface KvsDriverConnection extends KvsClient, KvsSubscriber {
  on(event: string, listener: (...args: never[]) => void): unknown;
  connect(): Promise<void>;
  quit(): Promise<unknown>;
  disconnect(): void;
}

export type KvsDriver = new (url: string, options: Record<string, unknown>) => KvsDriverConnection;

/** driver を読み込む (KVS を使うときだけ呼ばれる)。 */
export async function loadKvsDriver(): Promise<KvsDriver> {
  const loaded = (await import(DRIVER_MODULE)) as { default?: unknown; Redis?: unknown };
  const driver = (loaded.default ?? loaded.Redis) as KvsDriver | undefined;
  if (typeof driver !== "function") throw new Error("The KVS driver (ioredis) could not be loaded.");
  return driver;
}

export function kvsClientOptions(role: KvsRole): Record<string, unknown> {
  const subscriber = role === "subscriber";
  return {
    enableReadyCheck: false,
    lazyConnect: true,
    connectTimeout: CONNECT_TIMEOUT_MS,
    maxRetriesPerRequest: 1,
    // 購読の接続は、 つながる前に出した SUBSCRIBE を溜めて、 つながったら送る。
    enableOfflineQueue: subscriber,
    ...(subscriber ? {} : { commandTimeout: COMMAND_TIMEOUT_MS }),
    autoResubscribe: true,
    retryStrategy: (times: number) => Math.min(times * 500, MAX_RECONNECT_DELAY_MS),
  };
}

export interface KvsConnections {
  readonly client: KvsClient;
  readonly subscriber: KvsSubscriber | null;
  close(): Promise<void>;
}

export interface OpenKvsConnectionsOptions {
  /** driver (テストで差し替える)。 無ければ ioredis を読み込む。 */
  driver?: KvsDriver;
  /** 購読の接続も作るか (イベントを受けるプロセスだけ)。 */
  subscribe?: boolean;
  /** 接続の状態が変わったとき。 */
  onStatus?: (role: KvsRole, state: KvsConnectionState) => void;
}

/**
 * コマンド用 (と、 要るなら購読用) の接続を作る (購読中の接続はほかのコマンドを送れない)。
 * つながるのを待たずに返す。 つながらない間のコマンドはすぐ失敗する。
 */
export async function openKvsConnections(target: KvsTarget, options: OpenKvsConnectionsOptions = {}): Promise<KvsConnections> {
  const Driver = options.driver ?? (await loadKvsDriver());
  const onStatus = options.onStatus ?? (() => undefined);
  const url = target.connectionUrl();
  const roles: KvsRole[] = options.subscribe ? ["client", "subscriber"] : ["client"];
  const opened = new Map<KvsRole, KvsDriverConnection>();
  for (const role of roles) {
    const connection = new Driver(url, kvsClientOptions(role));
    // 'error' を受ける相手が居ないと ioredis は stderr に書く。 誤りの文は URL を含みうるので中身は捨てる。
    connection.on("error", () => onStatus(role, "down"));
    connection.on("close", () => onStatus(role, "down"));
    connection.on("ready", () => onStatus(role, "ready"));
    connection.connect().catch(() => onStatus(role, "down"));
    opened.set(role, connection);
  }
  return {
    client: opened.get("client")!,
    subscriber: opened.get("subscriber") ?? null,
    async close() {
      for (const connection of [...opened.values()].reverse()) {
        try {
          await connection.quit();
        } catch {
          connection.disconnect();
        }
      }
    },
  };
}
