import { describe, expect, it } from "vitest";
import { createRuleBasedSidecarClassifier, RULE_BASED_CLASSIFIER_MODEL } from "./classifier.js";
import { decideSidecarRoute } from "./route-policy.js";

const base = {
  acceptanceDefined: true, scopeDefined: true, sensitive: false, openQuestions: false,
} as const;

describe("rule-based sidecar classifier wiring", () => {
  it("decides large bounded work as parent instead of classifier_unavailable", async () => {
    const decision = await decideSidecarRoute(
      { ...base, kind: "local_fix_with_repro", size: "large" },
      createRuleBasedSidecarClassifier(),
    );
    expect(decision).toMatchObject({
      route: "parent", reason: "classifier_decided", source: "classifier",
      classifierModel: RULE_BASED_CLASSIFIER_MODEL,
    });
  });

  it("stays unconfident for other/small so the parent keeps it and the record shows why", async () => {
    const decision = await decideSidecarRoute(
      { ...base, kind: "other", size: "small" },
      createRuleBasedSidecarClassifier(),
    );
    expect(decision).toMatchObject({
      route: "parent", reason: "classifier_uncertain", classifierModel: RULE_BASED_CLASSIFIER_MODEL,
    });
  });
});
