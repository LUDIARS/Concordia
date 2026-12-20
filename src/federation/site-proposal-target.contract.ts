export default {
  post(
    result: { selectable: boolean; reason: string | null },
    input: {
      site: { status: string };
      connected: boolean;
      hqOwners: ReadonlyArray<{ platform: string; user_id: string }>;
      siteOwners: ReadonlyArray<{ platform: string; user_id: string }> | null;
    },
  ): boolean {
    if (input.site.status !== "active") {
      return result.selectable === false && result.reason === "site_inactive";
    }
    if (!input.connected) {
      return result.selectable === false && result.reason === "site_disconnected";
    }
    if (input.hqOwners.length === 0) {
      return result.selectable === false && result.reason === "hq_owner_unknown";
    }
    if (!input.siteOwners || input.siteOwners.length === 0) {
      return result.selectable === false && result.reason === "site_owner_unknown";
    }
    const hqSet = new Set(input.hqOwners.map((owner) => `${owner.platform}:${owner.user_id.trim()}`));
    const matched = input.siteOwners.every((owner) => hqSet.has(`${owner.platform}:${owner.user_id.trim()}`));
    if (!matched) {
      return result.selectable === false && result.reason === "owner_mismatch";
    }
    return result.selectable === true && result.reason === null;
  },
};
