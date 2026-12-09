import type { ManagementRepository } from "./repository.js";

export default {
  post(result: Awaited<ReturnType<ManagementRepository["sourceLastSeen"]>>, projects: readonly string[]): boolean {
    if (projects.length === 0) return result.length === 0;
    return new Set(result.map(({ source }) => source)).size === result.length
      && result.every(({ last_observed_at, last_received_at, last_seq }) =>
        Number.isSafeInteger(last_observed_at) && last_observed_at >= 0
        && Number.isSafeInteger(last_received_at) && last_received_at >= 0
        && Number.isSafeInteger(last_seq) && last_seq > 0);
  },
};
