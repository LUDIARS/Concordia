export default {
  post(result: string, kind: string): boolean {
    if (kind === "owner-task") return result === "web-instruction";
    if (kind === "kaizen-fix" || kind === "agent-request") return result === "card-approval";
    return false;
  },
};
