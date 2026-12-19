export default {
  post(
    result: { status: number; error: string } | null,
    input: { source?: string | null; widgetCallerVerified?: boolean },
  ): boolean {
    if (input.source !== "owner-widget") return true;
    if (input.widgetCallerVerified === true) return result === null;
    return result !== null && result.status === 403 && result.error === "widget_caller_token_required";
  },
};
