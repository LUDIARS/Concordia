import { modelReviewProvider } from "./model-review-adapter.js";
import type { SessionContract } from "./schema.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:7a77d46e */
import augurContract_45e59ea3 from './delegation-model-scope.contract.js'; /* augur-inject:contract-predicate:8f0a0865 */

export interface DelegationModelRequest {
  model?: string | null;
  reasoning_effort?: string;
}

export interface ParentDelegationModelContract {
  provider: string | null;
  terms: Pick<SessionContract, "model" | "effort">;
}

/**
 * 親セッションの作業契約 (model / effort) を委託の上書きへ入れてよいか。
 *
 * 契約の model / effort は親セッションの provider 向けの値 (claude-opus-5-5 / max 等)。
 * provider の違う委託 (Claude 親 → Codex テンプレート) へそのまま入れると、Codex に
 * `--model claude-opus-5-5` が渡り起動直後に 400 で止まる (Actio 042b0e71)。
 * 同じ系統 (claude 同士 / codex 同士) のとき、契約のモデルは呼び出しと有効な
 * テンプレートの両方が未指定の場合だけ補う。effort の継承は同系統で維持する。
 */
export function contractModelOverrides(
  contract: Pick<SessionContract, "model" | "effort"> | null,
  parentProvider: string | null,
  delegationProvider: string | null,
  requested: DelegationModelRequest | undefined,
  templateModel: string | null,
): DelegationModelRequest {
  const parentFamily = modelReviewProvider(parentProvider);
  const delegationFamily = modelReviewProvider(delegationProvider);
  const sameFamily = parentFamily !== null && parentFamily === delegationFamily;
  if (!contract || !sameFamily) {
    return { model: requested?.model, reasoning_effort: requested?.reasoning_effort };
  }
  return {
    model: requested?.model !== undefined || templateModel?.trim()
      ? requested?.model : contract.model?.value,
    reasoning_effort: contract.effort?.value ?? requested?.reasoning_effort,
  };
}
// @ts-expect-error augur-inject
contractModelOverrides = contract(contractModelOverrides, { ...augurContract_45e59ea3, contractId: 'delegation-template-model-C-1', mode: 'observe', sample: 1, where: 'src/contract/delegation-model-scope.ts:23', rule: 'contract-wrap', id: '45e59ea3' }); /* augur-inject:contract-wrap:45e59ea3 */
