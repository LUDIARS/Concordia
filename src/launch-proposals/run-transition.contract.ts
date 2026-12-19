export default {
  post(
    result: { action: string },
    current: { state: string },
  ): boolean {
    switch (current.state) {
      case "approved":
      case "launched":
        return result.action === "replay";
      case "dismissed":
      case "expired":
        return result.action === "conflict";
      case "pending":
      case "launch_failed":
        return result.action === "approve_and_launch";
      default:
        return result.action === "conflict";
    }
  },
};
