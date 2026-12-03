import { contract } from './ontime-runtime.js'; /* augur-inject:import:cd425086 */
import augurContract_8c6855d4 from './vite-lock.contract.mjs'; /* augur-inject:contract-predicate:ee8f03cd */
const VITE_ENTRY = "node_modules/vite";

/** Apply the Vite 6.4.6 npm release metadata to the existing Web lock entry. */
export function applyViteLockPatch(before, release) {
  const vite = before.packages?.[VITE_ENTRY];
  if (vite?.version !== "6.4.3") {
    return null;
  }
  if (release.name !== "vite" || release.version !== "6.4.6"
    || !release.dist?.tarball || !release.dist.integrity) {
    return null;
  }

  return {
    ...before,
    packages: {
      ...before.packages,
      [VITE_ENTRY]: {
        ...vite,
        version: release.version,
        resolved: release.dist.tarball,
        integrity: release.dist.integrity,
      },
    },
  };
}
// @ts-expect-error augur-inject
applyViteLockPatch = contract(applyViteLockPatch, { ...augurContract_8c6855d4, contractId: 'vite-lock-C-1', mode: 'observe', sample: 1, where: 'tools/vite-lock.mjs:4', rule: 'contract-wrap', id: '8c6855d4' }); /* augur-inject:contract-wrap:8c6855d4 */
