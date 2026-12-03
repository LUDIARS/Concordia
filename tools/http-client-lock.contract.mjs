import { isDeepStrictEqual } from "node:util";

export default {
  post(result, before, after, releases) {
    const allowed = new Map([
      ["node_modules/axios", ["1.20.0", "1.21.0"]],
      ["node_modules/follow-redirects", ["1.16.0", "1.16.2"]],
    ]);
    const { packages: previous, ...beforeHeader } = before;
    const { packages: current, ...afterHeader } = after;
    const valid = isDeepStrictEqual(beforeHeader, afterHeader)
      && Object.keys(previous).length === Object.keys(current).length
      && Object.entries(previous).every(([path, entry]) => {
        const versions = allowed.get(path);
        if (!versions) return isDeepStrictEqual(entry, current[path]);

        const name = path.slice("node_modules/".length);
        const release = releases[name];
        const { version, resolved, integrity, ...body } = current[path] ?? {};
        const oldBody = { ...entry };
        delete oldBody.version;
        delete oldBody.resolved;
        delete oldBody.integrity;
        return entry.version === versions[0] && version === versions[1]
          && version === release?.version
          && Boolean(release.dist?.tarball && release.dist.integrity)
          && resolved === release.dist.tarball && integrity === release.dist.integrity
          && isDeepStrictEqual(body, oldBody);
      })
      && Array.from(allowed.keys()).every((path) => Object.hasOwn(previous, path));
    return result === valid;
  },
};
