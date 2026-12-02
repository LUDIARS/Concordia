import { expect, it } from "vitest";
import { confirmDecision, isCancellation } from "./confirm-policy.js";

it("admits only pending proposals whose confirmation time has elapsed", () => {
  expect(confirmDecision("pending", 4, 5)).toBe("early");
  expect(confirmDecision("pending", 5, 5)).toBe("submit");
  expect(confirmDecision("submitted", 6, 5)).toBe("submitted");
  expect(confirmDecision("unknown", 6, 5)).toBe("reconcile");
  expect(confirmDecision("cancelled", 6, 5)).toBe("cancelled");
});

it("recognizes cancellation phrasing without matching a quoted command inside a request", () => {
  expect(isCancellation("「やめて」ください。")).toBe(true);
  expect(isCancellation("キャンセルして！")).toBe(true);
  expect(isCancellation("キャンセルのボタンを作って")).toBe(false);
});
