import type { Hideout, HideoutDenial, HideoutOperation } from "./policy.js";

export default {
  post(denial: HideoutDenial | null, room: Hideout, actorId: string, operation: HideoutOperation): boolean {
    const staff = room.viewers.find(viewer => viewer.id === actorId)?.reason === "approver";
    const canOperate = room.status === "open" && (actorId === room.requesterId || staff);
    const removesOwner = operation.action === "remove" && operation.userId === room.requesterId;
    return (denial === null) === (canOperate && !removesOwner);
  },
};
