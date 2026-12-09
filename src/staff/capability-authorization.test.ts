import { describe, expect, it } from "vitest";
import {
  authorizeStaffCapability,
  decideStaffCapability,
  isOwnerOnlyCapability,
  isStaffCapabilityAllowed,
} from "./capability-authorization.js";
import { NO_OWNER_PRINCIPAL, bindInputAuthority, parseOwnerPrincipal } from "./owner-principal.js";
import { CAPABILITY_MIN_ROLE, STAFF_CAPABILITIES, STAFF_ROLES, type StaffRole } from "./roles.js";

const OWNER = "100000000000000001";
const TRUSTED = "100000000000000002";
const OTHER = "100000000000000003";
const SLACK_OWNER = "UOWNER001";

const inputAuthority = bindInputAuthority(parseOwnerPrincipal({
  ownerDiscordIds: OWNER,
  trustedDiscordIds: TRUSTED,
  ownerSlackIds: SLACK_OWNER,
}));

const roster = (role: StaffRole | null) => ({ roleOf: async () => role });
const OWNER_ONLY = STAFF_CAPABILITIES.filter(isOwnerOnlyCapability);

describe("authorizeStaffCapability: owner only", () => {
  it("covers every capability except converse", () => {
    expect(OWNER_ONLY).toEqual([
      "reaction_workflow", "session_spawn", "session_control", "session_end",
      "merge_pr", "kill_switch", "host_shell", "knowledge_intake",
    ]);
  });

  it.each(OWNER_ONLY)("lets the owner %s whatever the roster role", async (capability) => {
    for (const role of [null, ...STAFF_ROLES]) {
      expect(await authorizeStaffCapability(roster(role), inputAuthority, "discord", OWNER, capability))
        .toMatchObject({ allowed: true, role });
    }
  });

  it.each(OWNER_ONLY)("refuses %s to a trusted sender and to others, even an executive", async (capability) => {
    for (const userId of [TRUSTED, OTHER]) {
      const result = await authorizeStaffCapability(roster("executive"), inputAuthority, "discord", userId, capability);
      expect(result.allowed).toBe(false);
      expect(result.detail).toContain("owner");
    }
  });

  it("checks the owner per platform", async () => {
    expect((await authorizeStaffCapability(roster(null), inputAuthority, "slack", SLACK_OWNER, "session_spawn")).allowed).toBe(true);
    expect((await authorizeStaffCapability(roster(null), inputAuthority, "slack", OWNER, "session_spawn")).allowed).toBe(false);
  });

  it("keeps converse open to everyone", async () => {
    for (const userId of [OWNER, TRUSTED, OTHER]) {
      expect((await authorizeStaffCapability(roster(null), inputAuthority, "discord", userId, "converse")).allowed).toBe(true);
    }
  });

  it("stops every owner-only operation while no owner is configured", async () => {
    const unset = bindInputAuthority(NO_OWNER_PRINCIPAL);
    for (const capability of OWNER_ONLY) {
      for (const role of [null, ...STAFF_ROLES]) {
        expect((await authorizeStaffCapability(roster(role), unset, "discord", OWNER, capability)).allowed).toBe(false);
        expect((await authorizeStaffCapability(roster(role), unset, "slack", SLACK_OWNER, capability)).allowed).toBe(false);
      }
    }
    expect((await authorizeStaffCapability(roster(null), unset, "discord", OWNER, "converse")).allowed).toBe(true);
  });
});

describe("decideStaffCapability: the roster role never changes the decision", () => {
  it("leaves every capability anyone may use at the lowest role, so the role need not be read", () => {
    for (const capability of STAFF_CAPABILITIES.filter((c) => !isOwnerOnlyCapability(c))) {
      expect(CAPABILITY_MIN_ROLE[capability]).toBe("staff");
    }
  });

  it("matches authorizeStaffCapability for every role, sender and capability", async () => {
    for (const capability of STAFF_CAPABILITIES) {
      for (const userId of [OWNER, TRUSTED, OTHER]) {
        const decided = decideStaffCapability(inputAuthority, "discord", userId, capability);
        expect(isStaffCapabilityAllowed(inputAuthority, "discord", userId, capability)).toBe(decided.allowed);
        for (const role of [null, ...STAFF_ROLES]) {
          const authorized = await authorizeStaffCapability(roster(role), inputAuthority, "discord", userId, capability);
          expect(authorized).toEqual({ ...decided, role });
        }
      }
    }
  });
});
