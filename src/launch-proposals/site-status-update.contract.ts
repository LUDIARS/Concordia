const TERMINAL = new Set(["launched", "dismissed", "expired"]);

export default {
  post(
    result: { apply: boolean; nextState?: string; createsHqTicket?: boolean },
    current: { state: string; target_site_id: string | null },
    report: { state: string },
    senderSiteId: string,
  ): boolean {
    if (result.createsHqTicket === true) return false;
    if (!current.target_site_id || current.target_site_id !== senderSiteId) {
      return result.apply === false;
    }
    if (TERMINAL.has(current.state) || current.state === "pending") {
      return result.apply === false;
    }
    if (report.state === "pending") {
      return current.state === "site_pending"
        ? result.apply === true && result.nextState === "site_pending"
        : result.apply === false;
    }
    if (report.state === "expired") {
      return current.state === "site_pending"
        ? result.apply === true && result.nextState === "expired"
        : result.apply === false;
    }
    if (report.state === "approved") {
      return (current.state === "site_pending" || current.state === "launch_failed")
        ? result.apply === true && result.nextState === "approved"
        : result.apply === false;
    }
    if (report.state === "launched" || report.state === "launch_failed" || report.state === "dismissed") {
      return result.apply === true && result.nextState === report.state;
    }
    return result.apply === false;
  },
};
