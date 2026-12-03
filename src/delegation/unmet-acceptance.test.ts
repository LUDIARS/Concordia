import { expect, it } from "vitest";
import { planUnmetAcceptance } from "./unmet-acceptance.js";

it("only routes verified violations back to implementation", () => {
  const violation = { criterion: "C-1 x(): fails", met: false };
  const uncovered = { criterion: "C-2 x(): not called", met: false };
  const selfReported = { criterion: "C-3 x(): unverified", met: false, note: "violated: calls 1, observed 1, violations 1 [post=1]" };
  const covered = { criterion: "C-4 x(): passes", met: true };
  expect(planUnmetAcceptance([violation, uncovered, selfReported, covered], [
    { ...violation, note: "violated: calls 2, observed 2, violations 1 [post=1]; latest post: failed" },
    { ...uncovered, note: "uncovered (not-called): calls 0, observed 0, violations 0" },
    covered,
  ])).toEqual({ work: [violation], waiting: [uncovered, selfReported] });
});
