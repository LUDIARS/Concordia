export default {
  post(result: boolean, issuedVia: string, evidence: string): boolean {
    if (typeof result !== "boolean") return false;
    if (issuedVia === "remote-instruction") {
      return result === (evidence === "remote-caller-token");
    }
    if (evidence === "remote-caller-token") {
      return result === false;
    }
    if (issuedVia === "widget-instruction") {
      return result === (evidence === "widget-caller+owner-device");
    }
    if (issuedVia === "web-instruction" || issuedVia === "card-approval") {
      return result === (evidence === "admin-token");
    }
    return false;
  },
};
