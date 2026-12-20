export default {
  post(
    result: { action: string },
    current: { state: string; target_site_id: string | null },
    siteId: string,
  ): boolean {
    switch (current.state) {
      case "pending":
      case "launch_failed":
        return result.action === "forward";
      case "site_pending":
        return current.target_site_id === siteId
          ? result.action === "replay"
          : result.action === "conflict";
      case "approved":
      case "launched":
        return result.action === "replay";
      case "dismissed":
      case "expired":
        return result.action === "conflict";
      default:
        return result.action === "conflict";
    }
  },
};
