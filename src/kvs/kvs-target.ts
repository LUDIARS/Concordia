/**
 * KVS (Excubitor の `garnet-app`) を使うかどうか (spec/feature/kvs-signals.md の SPEC-CC-KVS-TARGET)。
 *
 * - 既定は使わない。 今までどおり、 イベントはプロセスの中だけで回り、 presence は毎回 DB に書き、
 *   Codex の枠はプロセスごとに取り、 相談の上限は毎回 DB で判定する。
 * - `CONCORDIA_KVS=on` で使う。 接続 URL は `CONCORDIA_KVS_URL` (Excubitor が Vault から、 KVS を使うサービスにだけ渡し、
 *   入口で process.env から外して預かる。 src/db/process-credentials.ts)。 URL が無ければ止める (黙って KVS 無しで動かない)。
 * - URL を置いただけでは使わない。 切り替え (移行の段階 F) で `CONCORDIA_KVS=on` を置く。
 *
 * 接続 URL はパスワードを含むので、 目標 (target) の外へは出さない。
 *
 * SRP: env から KVS を使うかを決めることだけ。
 */
import { KVS_URL_ENV, processCredential } from "../db/process-credentials.js";

export { KVS_URL_ENV } from "../db/process-credentials.js";

export const KVS_SWITCH_ENV = "CONCORDIA_KVS";

export interface KvsDisabled {
  readonly kind: "none";
}

export const KVS_DISABLED: KvsDisabled = Object.freeze({ kind: "none" });

export class KvsTarget {
  readonly #url: string;

  constructor(url: string) {
    if (typeof url !== "string" || url.trim() === "") throw new Error("A KVS target needs a connection URL.");
    this.#url = url;
    Object.freeze(this);
  }

  get kind(): "kvs" {
    return "kvs";
  }

  /** 接続 URL。 driver へ渡すときだけ読む。 */
  connectionUrl(): string {
    return this.#url;
  }

  toJSON(): { kind: "kvs" } {
    return { kind: "kvs" };
  }

  toString(): string {
    return "[KvsTarget]";
  }

  [Symbol.for("nodejs.util.inspect.custom")](): string {
    return "KvsTarget { kind: 'kvs' }";
  }
}

export type KvsChoice = KvsDisabled | KvsTarget;

/** env から、 KVS を使うか (使うならその目標) を決める。 */
export function resolveKvsTarget(env: NodeJS.ProcessEnv = process.env): KvsChoice {
  const configured = String(env[KVS_SWITCH_ENV] ?? "").trim().toLowerCase();
  // 使わないときも、 URL が置かれていれば子へ渡さないよう外しておく。
  const url = processCredential(KVS_URL_ENV, env);
  if (configured === "" || configured === "off") return KVS_DISABLED;
  if (configured !== "on") throw new Error(`${KVS_SWITCH_ENV} must be 'on' or 'off'.`);
  if (url === null) {
    throw new Error(`${KVS_SWITCH_ENV}=on needs ${KVS_URL_ENV}. Excubitor passes it from Vault to the Concordia services that use the KVS.`);
  }
  return new KvsTarget(url);
}
