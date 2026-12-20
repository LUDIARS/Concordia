function expectedDateKey(nowMs: number): string {
  const date = new Date(nowMs);
  const yyyy = String(date.getFullYear()).padStart(4, "0");
  const mm = String(date.getMonth() + 1).padStart(2, "0");
  const dd = String(date.getDate()).padStart(2, "0");
  return `${yyyy}-${mm}-${dd}`;
}

function expectedHour(raw: number): number {
  if (!Number.isFinite(raw) || !Number.isInteger(raw)) return 8;
  if (raw < 0 || raw > 23) return 8;
  return raw;
}

export default {
  post(
    result: { kind: "send"; dateKey: string } | { kind: "skip"; reason: string },
    input: {
      nowMs: number;
      digestHour: number;
      pendingCount: number;
      lastSentDate: string | null;
      quiet: boolean;
    },
  ): boolean {
    if (input.quiet) {
      return result.kind === "skip" && result.reason === "quiet_hours";
    }
    const todayKey = expectedDateKey(input.nowMs);
    if (input.lastSentDate === todayKey) {
      return result.kind === "skip" && result.reason === "already_sent_today";
    }
    const hour = expectedHour(input.digestHour);
    if (new Date(input.nowMs).getHours() < hour) {
      return result.kind === "skip" && result.reason === "before_hour";
    }
    if (input.pendingCount <= 0) {
      return result.kind === "skip" && result.reason === "no_proposals";
    }
    return result.kind === "send" && result.dateKey === todayKey;
  },
};
