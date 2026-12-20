export default {
  post(
    result: { ok: true } | { ok: false; status: number; error: string },
    input: {
      directLoopback: boolean;
      presentedToken: string | null | undefined;
      configuredToken: string | null | undefined;
    },
  ): boolean {
    if (!result || typeof result.ok !== "boolean") return false;
    if (!input.directLoopback) {
      return !result.ok && result.status === 403 && result.error === "loopback_required";
    }
    if (!input.configuredToken) {
      return !result.ok && result.status === 403 && result.error === "remote_caller_token_not_configured";
    }
    const presented = input.presentedToken?.trim() ?? "";
    if (!presented) {
      return !result.ok && result.status === 401 && result.error === "remote_caller_token_required";
    }
    if (result.ok) {
      return presented === input.configuredToken;
    }
    return result.status === 403 && result.error === "remote_caller_token_mismatch" && presented !== input.configuredToken;
  },
};
