import type { SessionContract } from "./schema.js";
import type { DelegationModelRequest } from "./delegation-model-scope.js";
import { modelReviewProvider } from "./model-review-adapter.js";

export default {
  post(
    result: DelegationModelRequest,
    contract: Pick<SessionContract, "model" | "effort"> | null,
    parentProvider: string | null,
    delegationProvider: string | null,
    requested: DelegationModelRequest | undefined,
    templateModel: string | null,
  ): boolean {
    if (requested?.model !== undefined) return result.model === requested.model;
    if (templateModel?.trim()) return result.model === undefined;
    const parentFamily = modelReviewProvider(parentProvider);
    const inherited = parentFamily !== null && parentFamily === modelReviewProvider(delegationProvider)
      ? contract?.model?.value : undefined;
    return result.model === (inherited ?? undefined);
  },
};
