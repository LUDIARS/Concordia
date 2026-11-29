import { planBuildPlatforms, type BuildOs } from "./build-platform-policy.js";

export interface SavedBuildRequest {
  requestId: string;
  pullRequest: { repository: string };
  environment: { os: BuildOs };
}

/** @implements CC-BUILD-PLATFORM-02. Pass the trusted projection of Revisor's saved request. */
export async function dispatchPlatformBuild<T>(
  repository: string,
  requiredOs: readonly BuildOs[],
  request: SavedBuildRequest,
  dispatch: (requestId: string) => Promise<T>,
): Promise<T | { status: "skipped" }> {
  const { remote } = planBuildPlatforms(repository, requiredOs);
  if (request.pullRequest.repository.toLowerCase() !== repository.toLowerCase()
    || !remote.some(target => target.platform.os === request.environment.os)) {
    return { status: "skipped" };
  }
  return dispatch(request.requestId);
}
