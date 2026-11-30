import { describe, expect, it } from "vitest";
import { WsReceiverRegistry } from "./ws-receivers.js";

describe("WsReceiverRegistry", () => {
  it("counts open sockets per session and forgets a session when the last one closes", () => {
    const registry = new WsReceiverRegistry();
    registry.opened("s1");
    registry.opened("s1");
    registry.opened("s2");
    expect(registry.count("s1")).toBe(2);
    expect(registry.has("s2")).toBe(true);

    registry.closed("s1");
    expect(registry.has("s1")).toBe(true);
    registry.closed("s1");
    expect(registry.has("s1")).toBe(false);
    expect(registry.entries()).toEqual([["s2", 1]]);
  });

  it("never goes negative on an unmatched close", () => {
    const registry = new WsReceiverRegistry();
    registry.closed("ghost");
    expect(registry.count("ghost")).toBe(0);
    expect(registry.entries()).toEqual([]);
  });
});
