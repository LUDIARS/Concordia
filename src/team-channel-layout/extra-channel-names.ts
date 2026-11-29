import { contract } from './ontime-runtime.js'; /* augur-inject:import:0adfaa0d */
import augurContract_1cfa391f from './extra-channel-names.contract.js'; /* augur-inject:contract-predicate:7b66d60a */
/** Normalize the complete setting or reject it without applying a partial list. */
export function normalizeExtraChannelNames(value: unknown, reservedNames: ReadonlySet<string>): string[] | null {
  if (!Array.isArray(value) || value.length > 20) return null;
  const names = new Set<string>();
  for (const input of value) {
    if (typeof input !== "string") return null;
    const name = input.trim();
    if (!name || name.length > 100 || reservedNames.has(name) || names.has(name)) return null;
    names.add(name);
  }
  return [...names];
}
// @ts-expect-error augur-inject
normalizeExtraChannelNames = contract(normalizeExtraChannelNames, { ...augurContract_1cfa391f, contractId: 'team-extra-channels-C-206', mode: 'observe', sample: 1, where: 'src/team-channel-layout/extra-channel-names.ts:2', rule: 'contract-wrap', id: '1cfa391f' }); /* augur-inject:contract-wrap:1cfa391f */
