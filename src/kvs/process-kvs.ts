/**
 * プロセスの入口で KVS を開き、 配り先の表 (src/db/credential-distribution.ts) に従って仕組みをつなぐ
 * (spec/feature/kvs-signals.md の SPEC-CC-KVS-PROCESSES)。
 *
 * - 表で KVS を使わないプロセスは、 `CONCORDIA_KVS=on` が届いても開かない (資格情報は入口で env から外すだけ)。
 * - 使うプロセスは、 表の役のとおりにイベントの中継 (出す・受ける)・Codex の枠の写し・presence をつなぐ。
 * - 既定 (`CONCORDIA_KVS` 無し) は何もしない (ioredis を読み込まない)。
 * - KVS を開けなかった (driver が無いなど) ときは、 起動を止めずに KVS 無しで動く (記録だけ残す)。
 *   `CONCORDIA_KVS` の値の誤り・URL が無いのは設定の誤りなので止める。
 *
 * SRP: 入口での組み立てだけ。
 */
import { installCodexRateSharedCache } from "../cost/codex-rate-limits.js";
import { requireCredentialGrant, type CredentialGrant } from "../db/credential-distribution.js";
import { createCodexRateSharedCache } from "./codex-rate-shared-cache.js";
import { defaultKvsLog, NO_KVS, openConcordiaKvs, type ConcordiaKvs, type KvsLog, type OpenConcordiaKvsOptions } from "./concordia-kvs.js";
import { startEventRelay, type EventRelayHandle, type RelayableBus } from "./event-relay.js";
import { resolveKvsTarget } from "./kvs-target.js";
import { KvsSessionPresence } from "./session-presence.js";

export interface ProcessKvs {
  readonly grant: CredentialGrant;
  readonly kvs: ConcordiaKvs;
  /** heartbeat を受けるプロセスの presence (表で使うときだけ)。 */
  readonly presence: KvsSessionPresence | null;
  readonly relay: EventRelayHandle;
  stop(): Promise<void>;
}

export interface StartProcessKvsOptions extends Pick<OpenConcordiaKvsOptions, "connect" | "driver" | "prefix"> {
  /** Excubitor の code (表の行)。 */
  code: string;
  bus: RelayableBus;
  env?: NodeJS.ProcessEnv;
  /** 記録 (既定は logger の `kvs`)。 */
  log?: KvsLog;
  /** Codex の枠の写しを入れる口 (テストで差し替える)。 */
  installCodexRateCache?: typeof installCodexRateSharedCache;
}

export async function startProcessKvs(options: StartProcessKvsOptions): Promise<ProcessKvs> {
  const grant = requireCredentialGrant(options.code);
  const env = options.env ?? process.env;
  const log = options.log ?? defaultKvsLog();
  // 表で使わないプロセスも、 届いた URL は env から外す (resolveKvsTarget が預かる)。
  const target = resolveKvsTarget(env);
  let kvs: ConcordiaKvs = NO_KVS;
  if (grant.kvs && target.kind === "kvs") {
    try {
      kvs = await openConcordiaKvs({
        target,
        subscribe: grant.eventRelay === "subscribe",
        log,
        ...(options.connect ? { connect: options.connect } : {}),
        ...(options.driver ? { driver: options.driver } : {}),
        ...(options.prefix ? { prefix: options.prefix } : {}),
      });
    } catch (error) {
      log.error(`kvs_open_failed process=${grant.code} reason=${(error as Error).name}; running without the KVS`);
      kvs = NO_KVS;
    }
  } else if (target.kind === "kvs") {
    log.info(`kvs not used by process=${grant.code} (credential distribution)`);
  }
  const install = options.installCodexRateCache ?? installCodexRateSharedCache;
  if (grant.codexRateCache) install(createCodexRateSharedCache(kvs));
  const relay = await startEventRelay({ kvs, bus: options.bus, mode: grant.eventRelay });
  if (kvs.enabled) log.info(`kvs ready process=${grant.code} relay=${relay.mode}`);
  return {
    grant,
    kvs,
    presence: grant.sessionPresence && kvs.enabled ? new KvsSessionPresence(kvs) : null,
    relay,
    async stop() {
      relay.stop();
      if (grant.codexRateCache) install(null);
      await kvs.close();
    },
  };
}
