import { describe, expect, it } from "vitest";
import { selectAssignableRole } from "./policy.js";

const safe = { id: "role", name: "Clicker", managed: false, permissions: 0n, mentionable: false, hoist: false };

describe("selectAssignableRole", () => {
  it("requires an exact name from the team settings and a unique match", () => {
    expect(selectAssignableRole("Clicker", [], [safe])).toEqual({ error: "role_not_configured" });
    expect(selectAssignableRole("Clicker", ["Clicker"], [])).toEqual({ error: "role_not_found" });
    expect(selectAssignableRole("Clicker", ["Clicker"], [safe, { ...safe, id: "duplicate" }]))
      .toEqual({ error: "role_name_ambiguous" });
    expect(selectAssignableRole("Clicker", ["Clicker"], [safe])).toEqual({ roleId: "role" });
  });

  it.each([{ managed: true }, { permissions: 1n }, { mentionable: true }, { hoist: true }])(
    "rejects an unsafe role: %o", unsafe => {
      expect(selectAssignableRole("Clicker", ["Clicker"], [{ ...safe, ...unsafe }])).toEqual({ error: "unsafe_role" });
    },
  );
});
