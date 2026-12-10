/**
 * アプリから見た KVS (spec/feature/kvs-signals.md の SPEC-CC-KVS-FAILURE)。
 *
 * KVS は速さと通知のためだけにある。 正しさ (キュー・記録・lease・予算の予約) は DB が持つ。 だから KVS の失敗は呼ぶ側へ
 * 投げない:
 * - 接続が無い・落ちた・コマンドが失敗した → 既定の値を返し、 状態の変わり目 (落ちた・戻った) だけを記録する。
 *   呼ぶ側は KVS が無いときの動き (今までの動き) に戻る。
 * - 許可リストに合わない書き込み (KvsSchemaError) はコードの誤り。 KVS には送らず、 error で記録する (値は書かない)。
 *
 * KVS を使わない設定 (既定) では `NO_KVS` を返す。 どの操作も何もしない。
 *
 * SRP: 口の失敗を投げない形に包むことと、 env から開くことだけ。
 */
import { randomBytes } from "node:crypto";
import { createChildLogger } from "../shared/logger.js";
import { openKvsConnections, type KvsConnectionState, type KvsConnections, type KvsDriver, type KvsRole, type OpenKvsConnectionsOptions } from "./kvs-connection.js";
import { checkKeyPrefix, createKvsPort, PRODUCTION_KEY_PREFIX, type KvsPort } from "./kvs-port.js";
import { KvsSchemaError } from "./kvs-schema.js";
import { resolveKvsTarget, type KvsChoice, type KvsTarget } from "./kvs-target.js";

export interface KvsLog {
  info(message: string): void;
  warn(message: string): void;
  error(message: string): void;
}

export interface ConcordiaKvs {
  readonly enabled: boolean;
  /** このプロセスの印 (自分が出した中継を自分で受け直さないため)。 */
  readonly origin: string;
  /** コマンドを送れる状態か。 */
  available(): boolean;
  /** 購読が生きているか。 */
  listening(): boolean;
  /** 口の操作を 1 つ行う。 失敗しても投げず `fallback` を返す。 `label` は記録に残す操作の名前 (固定の文字列)。 */
  call<T>(label: string, operation: (port: KvsPort) => Promise<T>, fallback: T): Promise<T>;
  /** 接続の状態を受ける (kvs-connection.ts の onStatus)。 */
  connectionStatus(role: KvsRole, state: KvsConnectionState): void;
  close(): Promise<void>;
}

/** プロセスごとの印。 */
export function processOrigin(): string {
  return randomBytes(8).toString("hex");
}

/** KVS を使わないときの口。 */
export const NO_KVS: ConcordiaKvs = Object.freeze({
  enabled: false,
  origin: "0000000000000000",
  available: () => false,
  listening: () => false,
  call: async <T>(_label: string, _operation: (port: KvsPort) => Promise<T>, fallback: T): Promise<T> => fallback,
  connectionStatus: () => undefined,
  close: async () => undefined,
});

/** KVS の記録の既定 (logger の `kvs`)。 */
export const defaultKvsLog = (): KvsLog => {
  const log = createChildLogger("kvs");
  return { info: (m) => log.info(m), warn: (m) => log.warn(m), error: (m) => log.error(m) };
};

/** 口を包んで、 失敗を投げない KVS にする。 */
export function createConcordiaKvs(input: {
  port: KvsPort;
  close?: () => Promise<void>;
  log?: KvsLog;
  origin?: string;
  /** 購読の接続を持つか。 */
  subscribes?: boolean;
}): ConcordiaKvs {
  const { port } = input;
  const log = input.log ?? defaultKvsLog();
  const status: Record<KvsRole, KvsConnectionState | "connecting"> = { client: "connecting", subscriber: input.subscribes ? "connecting" : "down" };
  let reportedDown = false;

  const markDown = (label: string): void => {
    if (reportedDown) return;
    reportedDown = true;
    log.warn(`kvs_unavailable operation=${label}`);
  };
  const markUp = (): void => {
    if (!reportedDown) return;
    reportedDown = false;
    log.info("kvs_restored");
  };

  return {
    enabled: true,
    origin: input.origin ?? processOrigin(),
    available: () => status.client === "ready",
    listening: () => status.subscriber === "ready",

    connectionStatus(role, state) {
      const before = status[role];
      status[role] = state;
      if (role === "client") {
        if (state === "ready") markUp();
        else markDown("connection");
      }
      if (role === "subscriber" && state === "ready" && before !== "ready") {
        port.resubscribe().catch(() => {
          // 次につながったときにまた送る。
        });
      }
    },

    async call<T>(label: string, operation: (p: KvsPort) => Promise<T>, fallback: T): Promise<T> {
      try {
        const result = await operation(port);
        markUp();
        return result;
      } catch (error) {
        if (error instanceof KvsSchemaError) {
          // コードの誤り。 中身 (値) は記録しない。 理由の文は種類と項目の名前だけ。
          log.error(`kvs_write_rejected operation=${label} reason=${error.message}`);
          return fallback;
        }
        markDown(label);
        return fallback;
      }
    },

    close: input.close ?? (async () => undefined),
  };
}

export interface OpenConcordiaKvsOptions {
  env?: NodeJS.ProcessEnv;
  target?: KvsChoice;
  /** キーの接頭辞 (テストだけが `test:...:` を渡す)。 */
  prefix?: string;
  /** イベントを受けるか (購読の接続を作るか)。 */
  subscribe?: boolean;
  /** 接続を作る (テストで差し替える)。 */
  connect?: (target: KvsTarget, options: OpenKvsConnectionsOptions) => Promise<KvsConnections>;
  driver?: KvsDriver;
  log?: KvsLog;
}

/** env から KVS を開く。 使わない設定 (既定) なら `NO_KVS` (driver を読み込まない)。 */
export async function openConcordiaKvs(options: OpenConcordiaKvsOptions = {}): Promise<ConcordiaKvs> {
  const target = options.target ?? resolveKvsTarget(options.env ?? process.env);
  if (target.kind !== "kvs") return NO_KVS;
  // 接頭辞は接続する前に確かめる (断ったときに接続を残さない)。
  const prefix = checkKeyPrefix(options.prefix ?? PRODUCTION_KEY_PREFIX);
  const connect = options.connect ?? openKvsConnections;
  let kvs: ConcordiaKvs | null = null;
  const pending: Array<[KvsRole, KvsConnectionState]> = [];
  const connections = await connect(target, {
    ...(options.driver ? { driver: options.driver } : {}),
    subscribe: options.subscribe === true,
    onStatus: (role, state) => (kvs ? kvs.connectionStatus(role, state) : pending.push([role, state])),
  });
  const port = createKvsPort({ client: connections.client, subscriber: connections.subscriber, prefix });
  kvs = createConcordiaKvs({
    port,
    close: () => connections.close(),
    subscribes: connections.subscriber !== null,
    ...(options.log ? { log: options.log } : {}),
  });
  for (const [role, state] of pending) kvs.connectionStatus(role, state);
  return kvs;
}
