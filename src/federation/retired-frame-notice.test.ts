import { describe, expect, it } from "vitest";
import { createRetiredFrameNotice, isRetiredFrameType } from "./retired-frame-notice.js";

describe("retired frame notice", () => {
  it("recognises usage-report as retired and live frames as not retired", () => {
    expect(isRetiredFrameType("usage-report")).toBe(true);
    expect(isRetiredFrameType("activity-report")).toBe(false);
  });

  it("notifies once per site within one connection", () => {
    const notice = createRetiredFrameNotice();
    expect(notice.shouldNotify("site-a", "usage-report")).toBe(true);
    expect(notice.shouldNotify("site-a", "usage-report")).toBe(false);
    expect(notice.shouldNotify("site-b", "usage-report")).toBe(true);
  });

  it("notifies again on a new connection", () => {
    expect(createRetiredFrameNotice().shouldNotify("site-a", "usage-report")).toBe(true);
    expect(createRetiredFrameNotice().shouldNotify("site-a", "usage-report")).toBe(true);
  });
});
