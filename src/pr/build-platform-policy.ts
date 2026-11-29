import { contract } from './ontime-runtime.js'; /* augur-inject:import:14c79ba4 */
import augurContract_c62aee3c from './build-platform-policy.contract.js'; /* augur-inject:contract-predicate:af3d485b */
export const BUILD_PLATFORMS = Object.freeze({
  windows: Object.freeze({ os: "windows", location: "hq" } as const),
  macos: Object.freeze({ os: "macos", location: "gromac" } as const),
  linux: Object.freeze({ os: "linux", location: "codex-cloud" } as const),
});

export type BuildOs = keyof typeof BUILD_PLATFORMS;
export type RemoteBuildOs = Exclude<BuildOs, "windows">;
export type RemoteBuildPlatform = (typeof BUILD_PLATFORMS)[RemoteBuildOs];
export interface BuildPlan {
  local: typeof BUILD_PLATFORMS.windows;
  remote: readonly { repository: string; platform: RemoteBuildPlatform }[];
}

const CORE_REPOSITORIES = new Set(["ludiars/revisor", "ludiars/excubitor", "ludiars/concordia"]);
const REMOTE_PLATFORMS = [BUILD_PLATFORMS.macos, BUILD_PLATFORMS.linux] as const;

/** @implements CC-BUILD-PLATFORM-01. The repository is Revisor's owner/name identifier. */
export function planBuildPlatforms(repository: string, requiredOs: readonly BuildOs[]): BuildPlan {
  const remote = CORE_REPOSITORIES.has(repository.toLowerCase())
    ? REMOTE_PLATFORMS.filter(platform => requiredOs.includes(platform.os)).map(platform => ({ repository, platform }))
    : [];
  return { local: BUILD_PLATFORMS.windows, remote };
}
// @ts-expect-error augur-inject
planBuildPlatforms = contract(planBuildPlatforms, { ...augurContract_c62aee3c, contractId: 'build-platform-C-601', mode: 'observe', sample: 1, where: 'src/pr/build-platform-policy.ts:19', rule: 'contract-wrap', id: 'c62aee3c' }); /* augur-inject:contract-wrap:c62aee3c */
