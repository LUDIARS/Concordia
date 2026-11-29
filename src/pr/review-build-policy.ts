import { planBuildPlatforms, type RemoteBuildOs } from "./build-platform-policy.js";
import type { BuildDispatchResult } from "./excubitor-build-dispatch.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:0a9369d9 */
import augurContract_1d4a0714 from './review-build-policy.contract.js'; /* augur-inject:contract-predicate:2f17e49e */
import augurContract_d5bcf456 from './review-build-followup.contract.js'; /* augur-inject:contract-predicate:616bfd30 */

export interface ReviewBuildProfile {
  repository: string;
  os: RemoteBuildOs;
  changePrefixes: readonly string[];
  tests: readonly string[];
  inputs: readonly string[];
  arch: string;
  toolchain: string;
}

export function selectReviewBuilds(
  repository: string, profiles: readonly ReviewBuildProfile[], changedPaths: readonly string[],
): readonly ReviewBuildProfile[] {
  const matching = profiles.filter(profile => profile.repository.toLowerCase() === repository.toLowerCase()
    && profile.changePrefixes.some(prefix => changedPaths.some(path => path === prefix || path.startsWith(prefix + "/"))));
  return planBuildPlatforms(repository, matching.map(profile => profile.os)).remote.flatMap(({ platform }) =>
    matching.filter(profile => profile.os === platform.os).slice(0, 1));
}
// @ts-expect-error augur-inject
selectReviewBuilds = contract(selectReviewBuilds, { ...augurContract_1d4a0714, contractId: 'review-build-C-611', mode: 'observe', sample: 1, where: 'src/pr/review-build-policy.ts:14', rule: 'contract-wrap', id: '1d4a0714' }); /* augur-inject:contract-wrap:1d4a0714 */

export function reviewBuildFollowup(status: BuildDispatchResult["status"]): "reconcile" | "notify" {
  return status === "accepted" || status === "pending" || status === "unknown" ? "reconcile" : "notify";
}
// @ts-expect-error augur-inject
reviewBuildFollowup = contract(reviewBuildFollowup, { ...augurContract_d5bcf456, contractId: 'review-build-C-612', mode: 'observe', sample: 1, where: 'src/pr/review-build-policy.ts:23', rule: 'contract-wrap', id: 'd5bcf456' }); /* augur-inject:contract-wrap:d5bcf456 */
