import type { BuildOs, BuildPlan } from "./build-platform-policy.js";

const coreRepository = /^ludiars\/(concordia|excubitor|revisor)$/i;

export default {
  post(plan: BuildPlan, repository: string, requiredOs: readonly BuildOs[]): boolean {
    const eligible = coreRepository.test(repository);
    const macos = eligible && requiredOs.includes("macos");
    const linux = eligible && requiredOs.includes("linux");
    return plan.local.os === "windows" && plan.local.location === "hq"
      && plan.remote.length === Number(macos) + Number(linux)
      && plan.remote.every(request => request.repository === repository)
      && plan.remote.some(request => request.platform.os === "macos" && request.platform.location === "gromac") === macos
      && plan.remote.some(request => request.platform.os === "linux" && request.platform.location === "codex-cloud") === linux;
  },
};
