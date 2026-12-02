import { expect, it } from "vitest";
import { wakeUtterance } from "./wake-policy.js";

it("normalizes wake phrases and only matches at the beginning", () => {
  expect(wakeUtterance("　Ｃｃ、依頼して。", ["cc"], false)).toBe("依頼して。");
  expect(wakeUtterance("あの、Cc、依頼して", ["Cc"], false)).toBeNull();
  expect(wakeUtterance("Ccache", ["Cc"], false)).toBeNull();
  expect(wakeUtterance("「はいＣｃ！」", ["はい", "はいCc"], false)).toBe("");
});

it("allows followup without repeating the wake phrase", () => {
  expect(wakeUtterance("　Concordia の件", ["Cc"], true)).toBe("Concordia の件");
  expect(wakeUtterance("　Concordia の件", ["Cc"], false)).toBeNull();
});
