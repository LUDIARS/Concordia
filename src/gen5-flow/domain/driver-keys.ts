/**
 * 送り手が積む記録・ジョブ・Conflux への提案の決定的なキー (純関数、 spec/feature/gen5-flow-driver.md)。
 *
 * 同じ元の出来事からは何度呼んでも同じキーになる (冪等の根拠)。 元のキーは長さと文字が揃わないので、
 * sha256 の先頭 24 桁に縮める (変更列の event_key は 200 文字・`[A-Za-z0-9._:/#-]` まで)。
 */
import { createHash } from "node:crypto";
import { CC_SOURCE } from "./steps.js";

export function gen5Digest(value: string): string {
  return createHash("sha256").update(value, "utf8").digest("hex").slice(0, 24);
}

/** Cc が積む記録の event_key: `cc:<kind>:<元のキーの digest>[:<添え字>]`。 */
export function gen5EventKey(kind: string, originKey: string, suffix?: string): string {
  return `${CC_SOURCE}:${kind}:${gen5Digest(originKey)}${suffix ? `:${gen5Digest(suffix)}` : ""}`;
}

export type Gen5JobKind = "proposal" | "adoption" | "implement" | "replay";

/** 永続ジョブのキー。 元の event_key (または受付台帳の観測キー) から決まる。 */
export function gen5JobKey(kind: Gen5JobKind, originKey: string): string {
  return `${kind}:${gen5Digest(originKey)}`;
}

/** Conflux の提案口に渡す proposalId (元の event_key 由来。 再送しても同じ)。 */
export function gen5ProposalId(originEventKey: string): string {
  return `cc-gen5-${gen5Digest(originEventKey)}`;
}

/** 受付台帳の記録を段階の判定に渡すときの元のキー。 */
export function mergeReturnOriginKey(observationKey: string, status: string): string {
  return `merge-return:${status}:${observationKey}`;
}
