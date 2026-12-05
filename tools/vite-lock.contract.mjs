import { isDeepStrictEqual } from "node:util";

export default {
  post(after, before, release) {
    const original = before.packages?.["node_modules/vite"];
    if (original?.version !== "6.4.3" || release.name !== "vite"
      || release.version !== "6.4.6" || !release.dist?.tarball || !release.dist.integrity) {
      return after === null;
    }
    if (!after) return false;

    const expected = structuredClone(after);
    const vite = expected.packages["node_modules/vite"];
    if (vite.version !== "6.4.6" || vite.version !== release.version
      || vite.resolved !== release.dist.tarball || vite.integrity !== release.dist.integrity) {
      return false;
    }

    vite.version = original.version;
    vite.resolved = original.resolved;
    vite.integrity = original.integrity;
    return isDeepStrictEqual(expected, before);
  },
};
