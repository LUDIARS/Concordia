import type { Hideout, HideoutOperation, HideoutUpdate } from "./policy.js";

export default {
  post(next: HideoutUpdate, room: Hideout, operation: HideoutOperation): boolean {
    if (operation.action === "close") {
      return next.status === "closed" && next.viewers === room.viewers;
    }
    const previous = room.viewers.find(viewer => viewer.id === operation.userId);
    const current = next.viewers.find(viewer => viewer.id === operation.userId);
    const delta = operation.action === "invite" ? (previous ? 0 : 1) : (previous ? -1 : 0);
    return next.status === "open" && next.viewers.length === room.viewers.length + delta
      && room.viewers.every(viewer => viewer.id === operation.userId || next.viewers.includes(viewer))
      && (operation.action === "remove" ? !current : current?.reason === (previous?.reason ?? "invited"));
  },
};
