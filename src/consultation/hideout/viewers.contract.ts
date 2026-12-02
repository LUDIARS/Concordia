import type { HideoutViewer } from "./policy.js";

export default {
  post(viewers: HideoutViewer[], requesterId: string, approvers: readonly string[]): boolean {
    const expected = new Set(approvers.filter(id => id !== requesterId));
    return viewers.length === expected.size + 1
      && viewers.filter(viewer => viewer.reason === "requester" && viewer.id === requesterId).length === 1
      && viewers.every(viewer => viewer.id === requesterId || (viewer.reason === "approver" && expected.delete(viewer.id)))
      && expected.size === 0;
  },
};
