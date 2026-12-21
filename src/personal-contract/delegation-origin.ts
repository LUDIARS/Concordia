/**
 * HTTP の委託 API (`POST /v1/delegation/invoke`) から来た委託の起点 (`origin`) を決める純関数。
 *
 * 持ち主の決定 (neco 2026-12-10): 「個人の依頼であればよしとする」。持ち主本人が自分のセッションで頼んだ委託は、
 * 持ち主本人の依頼として個人契約で起動してよい。決め方は次の順。
 *
 *  1. 要求そのものの起点 (管理トークン・内部トークン付きの行為者) が `self` / `other` なら、それに従う。
 *  2. 子会社 (subsidiary_id) を名乗る委託は、他人の依頼なので `self-automation` のまま (個人契約では断る)。
 *  3. 親セッションが持ち主本人のセッションなら `self`。持ち主本人のセッションとは次をすべて満たすもの。
 *     - 起動の起点 (`launch_origin`) が `self`、または記録が無い (持ち主が端末で直接開いたセッション)
 *     - 子会社のセッションではない (`subsidiary_id` が無い)
 *     - 相談 API のセッション (`consult_api`) や別アカウントのセッション (`account = separate`) ではない
 *  4. それ以外 (親が無い・親が無人起動・親が他人起点) は `self-automation`。
 *
 * 注: 親セッション id は呼び出し側 (Lictor が刻印する `x-concordia-session-id` など) が渡す値で、Cc の HTTP API には
 * 利用者ごとの認証がまだ無い (C8)。loopback の呼び出し元を信頼する前提は、ほかの委託 API と同じ。
 *
 * @implements spec/feature/personal-contract-auto-stop.md
 */

import { SESSION_ACCOUNT_METADATA_KEY } from "../conversation-hold/hold-policy.js";
import { CONSULT_API_METADATA_KEY } from "../consultation/api/consult-api-session.js";
import { LAUNCH_ORIGIN_METADATA_KEY, type LaunchOrigin } from "./launch-origin.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:e16e8647 */
import augurContract_94d137a4 from './owner-personal-session.contract.js';
import augurContract_b425d70b from './delegation-origin-secret.contract.js'; /* augur-inject:contract-predicate:07360a47 */ /* augur-inject:contract-predicate:f0932875 */

/** 親セッションを持ち主本人のものと見なさない印 (metadata のキー)。値があれば他人・相談の出どころ。 */
const NON_PERSONAL_PARENT_KEYS = ["subsidiary_id", CONSULT_API_METADATA_KEY] as const;

export interface DelegationOriginInput {
  /** 要求そのものから決めた起点 (requestLaunchOrigin の結果)。 */
  readonly requestOrigin: LaunchOrigin;
  /** body の subsidiary_id。子会社の委託なら値が入る。 */
  readonly subsidiaryId: string | null | undefined;
  /** 親セッションの metadata (JSON 文字列)。親が無ければ undefined、metadata が無ければ null。 */
  readonly parentMetadata: string | null | undefined;
  /**
   * 強制 ON のとき true。
   * - 親セッションの `x-concordia-session-secret` 照合結果 (`parentSecretVerified`) を必須にする。
   * - `launch_origin` の記録なしセッションを本人扱いしない (`requireExplicitSelf: true`)。
   */
  readonly enforceSessionSecret?: boolean;
  /** 親セッションの秘密照合が一致したか (`enforceSessionSecret: true` のとき必須)。 */
  readonly parentSecretVerified?: boolean;
}

export interface OwnerPersonalSessionOptions {
  /** true のとき、`launch_origin` の記録なしセッションを本人扱いしない (`launch_origin === "self"` のみ本人扱い)。 */
  readonly requireExplicitSelf?: boolean;
}

export function resolveDelegationOrigin(
  input: DelegationOriginInput,
): LaunchOrigin {
  if (input.requestOrigin !== "self-automation") return input.requestOrigin;
  if (input.subsidiaryId && input.subsidiaryId.trim()) return "self-automation";
  if (input.parentMetadata === undefined) return "self-automation";
  if (input.enforceSessionSecret && !input.parentSecretVerified) return "self-automation";
  return isOwnerPersonalSession(input.parentMetadata, { requireExplicitSelf: input.enforceSessionSecret })
    ? "self"
    : "self-automation";
}
// @ts-expect-error augur-inject
resolveDelegationOrigin = contract(resolveDelegationOrigin, { ...augurContract_b425d70b, contractId: 'session-secret-C-2405', mode: 'observe', sample: 1, where: 'src/personal-contract/delegation-origin.ts:52', rule: 'contract-wrap', id: 'b425d70b' }); /* augur-inject:contract-wrap:b425d70b */

/** 親セッションが持ち主本人のセッション (個人の依頼の出どころ) か。metadata が読めなければ false。 */
export function isOwnerPersonalSession(
  metadata: string | null,
  options?: OwnerPersonalSessionOptions,
): boolean {
  const requireExplicitSelf = options?.requireExplicitSelf === true;
  if (metadata === null || metadata.trim() === "") return !requireExplicitSelf;
  let parsed: unknown;
  try {
    parsed = JSON.parse(metadata);
  } catch {
    return false;
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return false;
  const record = parsed as Record<string, unknown>;
  const origin = record[LAUNCH_ORIGIN_METADATA_KEY];
  if (requireExplicitSelf) {
    if (origin !== "self") return false;
  } else if (origin !== undefined && origin !== null && origin !== "self") {
    return false;
  }
  if (record[SESSION_ACCOUNT_METADATA_KEY] === "separate") return false;
  return NON_PERSONAL_PARENT_KEYS.every((key) => record[key] === undefined || record[key] === null || record[key] === "");
}
// @ts-expect-error augur-inject
isOwnerPersonalSession = contract(isOwnerPersonalSession, { ...augurContract_94d137a4, contractId: 'session-secret-C-2404', mode: 'observe', sample: 1, where: 'src/personal-contract/delegation-origin.ts:61', rule: 'contract-wrap', id: '94d137a4' }); /* augur-inject:contract-wrap:94d137a4 */
