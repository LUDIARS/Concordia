import type { ReviewBuildProfile } from "./review-build-policy.js";

export default {
  post(result: readonly ReviewBuildProfile[], repository: string, profiles: readonly ReviewBuildProfile[], paths: readonly string[]): boolean {
    const core = /^ludiars\/(concordia|excubitor|revisor)$/i.test(repository);
    const expected = new Set(profiles.filter(profile => core && profile.repository.toLowerCase() === repository.toLowerCase()
      && profile.changePrefixes.some(prefix => paths.some(path => path === prefix || path.startsWith(prefix + "/"))))
      .map(profile => profile.os));
    return result.length === expected.size
      && new Set(result.map(profile => profile.os)).size === expected.size
      && result.every(profile => expected.has(profile.os) && profiles.includes(profile));
  },
};
