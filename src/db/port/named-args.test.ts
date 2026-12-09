import { describe, expect, it } from "vitest";
import { argsOf } from "./named-args.js";

describe("argsOf", () => {
  it("lists values in placeholder order, repeating names as the SQL does", () => {
    expect(argsOf({ guild: "g", through: "9", empty: null }, "guild", "through", "through", "empty")).toEqual(["g", "9", "9", null]);
  });

  it("throws for a missing name instead of binding NULL", () => {
    expect(() => argsOf({ guild: "g" }, "guild", "teamId")).toThrow("missing SQL argument: teamId");
  });
});
