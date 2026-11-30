import { describe, expect, it } from "vitest";
import { injectHttpFailureReply } from "./inject-failure-reply.js";

describe("injectHttpFailureReply", () => {
  it("explains a disconnected session in words a person can act on", () => {
    const reply = injectHttpFailureReply(409, "session_not_connected");
    expect(reply).toContain("届いていません");
    expect(reply).toContain("再起動");
  });

  it("keeps the status-only reply for other failures", () => {
    expect(injectHttpFailureReply(409, "other")).toBe("inject failed (409)");
    expect(injectHttpFailureReply(503)).toBe("inject failed (503)");
  });
});
