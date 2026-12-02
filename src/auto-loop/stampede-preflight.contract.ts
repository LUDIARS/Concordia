import type { Candidate } from "./policy.js";

export default {
  post(result: readonly Candidate[], candidates: readonly Candidate[]): boolean {
    return result.length === Math.min(candidates.length, 5)
      && result.every((item, index) => item === candidates[index]);
  },
};
