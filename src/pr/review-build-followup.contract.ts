import type { BuildDispatchResult } from "./excubitor-build-dispatch.js";

export default {
  post(result: "reconcile" | "notify", status: BuildDispatchResult["status"]): boolean {
    return result === (["accepted", "pending", "unknown"].includes(status) ? "reconcile" : "notify");
  },
};
