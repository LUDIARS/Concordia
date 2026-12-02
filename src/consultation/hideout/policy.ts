import { contract } from '../ontime-runtime.js'; /* augur-inject:import:cb198a51 */
import augurContract_226f7961 from './viewers.contract.js'; /* augur-inject:contract-predicate:2f139e7b */
import augurContract_23c214c5 from './authorization.contract.js'; /* augur-inject:contract-predicate:a91625bc */
import augurContract_1e0f86b7 from './operation.contract.js'; /* augur-inject:contract-predicate:58597e66 */
export interface HideoutViewer {
  id: string;
  reason: "requester" | "approver" | "invited";
}

export type HideoutOperation = { action: "invite" | "remove"; userId: string } | { action: "close" };

export interface Hideout {
  id: string;
  guildId: string;
  requesterId: string;
  channelId: string | null;
  status: "provisioning" | "open" | "closed";
  viewers: readonly HideoutViewer[];
  pending: HideoutOperation | null;
}

export type HideoutDenial = "not_ready" | "closed" | "not_allowed" | "cannot_remove_requester";
export type HideoutUpdate = Pick<Hideout, "status" | "viewers">;

export function hideoutViewers(requesterId: string, approvers: readonly string[]): HideoutViewer[] {
  return [
    { id: requesterId, reason: "requester" },
    ...[...new Set(approvers)].filter(id => id !== requesterId).map(id => ({ id, reason: "approver" as const })),
  ];
}
// @ts-expect-error augur-inject
hideoutViewers = contract(hideoutViewers, { ...augurContract_226f7961, contractId: 'hideout-C-1701', mode: 'observe', sample: 1, where: 'src/consultation/hideout/policy.ts:21', rule: 'contract-wrap', id: '226f7961' }); /* augur-inject:contract-wrap:226f7961 */

export function authorizeHideout(room: Hideout, actorId: string, operation: HideoutOperation): HideoutDenial | null {
  if (room.status === "provisioning") return "not_ready";
  if (room.status === "closed") return "closed";
  if (actorId !== room.requesterId && !room.viewers.some(viewer => viewer.id === actorId && viewer.reason === "approver")) {
    return "not_allowed";
  }
  if (operation.action === "remove" && operation.userId === room.requesterId) return "cannot_remove_requester";
  return null;
}
// @ts-expect-error augur-inject
authorizeHideout = contract(authorizeHideout, { ...augurContract_23c214c5, contractId: 'hideout-C-1702', mode: 'observe', sample: 1, where: 'src/consultation/hideout/policy.ts:28', rule: 'contract-wrap', id: '23c214c5' }); /* augur-inject:contract-wrap:23c214c5 */

export function applyHideoutOperation(room: Hideout, operation: HideoutOperation): HideoutUpdate {
  if (operation.action === "close") return { status: "closed", viewers: room.viewers };
  if (operation.action === "remove") return { status: "open", viewers: room.viewers.filter(viewer => viewer.id !== operation.userId) };
  return {
    status: "open",
    viewers: room.viewers.some(viewer => viewer.id === operation.userId)
      ? room.viewers
      : [...room.viewers, { id: operation.userId, reason: "invited" }],
  };
}
// @ts-expect-error augur-inject
applyHideoutOperation = contract(applyHideoutOperation, { ...augurContract_1e0f86b7, contractId: 'hideout-C-1703', mode: 'observe', sample: 1, where: 'src/consultation/hideout/policy.ts:38', rule: 'contract-wrap', id: '1e0f86b7' }); /* augur-inject:contract-wrap:1e0f86b7 */
