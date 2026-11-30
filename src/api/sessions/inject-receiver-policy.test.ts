import { describe, expect, it } from "vitest";
import { decideInjectReceiver, isLictorWrapped } from "./inject-receiver-policy.js";

const lictor = JSON.stringify({ wrapped_by: "lictor" });

describe("decideInjectReceiver", () => {
  it("refuses a Lictor session that has no live WebSocket", () => {
    expect(decideInjectReceiver({ metadata: lictor, hasReceiver: false })).toBe("not_connected");
  });

  it("delivers when a receiver is connected", () => {
    expect(decideInjectReceiver({ metadata: lictor, hasReceiver: true })).toBe("deliver");
  });

  it("does not judge sessions that are not wrapped by Lictor", () => {
    for (const metadata of [null, "", "not-json", "[]", JSON.stringify({ wrapped_by: "hook" })]) {
      expect(decideInjectReceiver({ metadata, hasReceiver: false })).toBe("deliver");
    }
  });
});

describe("isLictorWrapped", () => {
  it("reads only the wrapped_by marker", () => {
    expect(isLictorWrapped(lictor)).toBe(true);
    expect(isLictorWrapped(JSON.stringify({ wrapped_by: "LICTOR" }))).toBe(false);
  });
});
