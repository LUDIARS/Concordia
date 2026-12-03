import { isDeepStrictEqual } from "node:util";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:31ec5cd7 */
import augurContract_59a2b3e3 from './http-client-lock.contract.mjs'; /* augur-inject:contract-predicate:dd1aefac */

/** Verify the scoped security update against the release metadata used to generate it. */
export function verifyHttpClientLockUpdate(before, after, releases) {
  const expected = structuredClone(before);
  const upgrades = [
    ["axios", "1.20.0", "1.21.0"],
    ["follow-redirects", "1.16.0", "1.16.2"],
  ];
  for (const [name, previousVersion, fixedVersion] of upgrades) {
    const entry = expected.packages?.[`node_modules/${name}`];
    const release = releases[name];
    if (entry?.version !== previousVersion || release?.version !== fixedVersion
      || !release.dist?.tarball || !release.dist.integrity) return false;
    entry.version = release.version;
    entry.resolved = release.dist.tarball;
    entry.integrity = release.dist.integrity;
  }
  return isDeepStrictEqual(expected, after);
}
// @ts-expect-error augur-inject
verifyHttpClientLockUpdate = contract(verifyHttpClientLockUpdate, { ...augurContract_59a2b3e3, contractId: 'http-client-lock-C-1', mode: 'observe', sample: 1, where: 'tools/http-client-lock.mjs:4', rule: 'contract-wrap', id: '59a2b3e3' }); /* augur-inject:contract-wrap:59a2b3e3 */
