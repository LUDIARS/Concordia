export default {
  post(
    result: { readonly launchOrigin: "self"; readonly ownerStampVerified: true } | null,
    input: {
      readonly claimedLaunchOrigin: string | null | undefined;
      readonly presentedStamp: string | null | undefined;
      readonly configuredStamp: string | null | undefined;
    },
  ): boolean {
    const hasClaimed = typeof input.claimedLaunchOrigin === "string" && input.claimedLaunchOrigin.trim().length > 0;
    const supplied = typeof input.presentedStamp === "string" ? input.presentedStamp.trim() : "";
    const configured = typeof input.configuredStamp === "string" ? input.configuredStamp : "";
    const stampOk = configured.length >= 32 && supplied.length > 0 && supplied === configured;
    if (hasClaimed || !stampOk) {
      return result === null;
    }
    return result !== null && result.launchOrigin === "self" && result.ownerStampVerified === true;
  },
};
