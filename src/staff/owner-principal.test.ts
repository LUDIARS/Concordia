import { describe, expect, it, vi } from "vitest";
import {
  NO_OWNER_PRINCIPAL,
  bindInputAuthority,
  hasAnyOwner,
  isOwnerBy,
  ownerIdsOf,
  parseOwnerPrincipal,
  resolveInputAuthority,
} from "./owner-principal.js";
import { loadOwnerPrincipal, readOwnerPrincipal } from "./owner-principal-env.js";

const OWNER = "100000000000000001";
const TRUSTED = "100000000000000002";
const OTHER = "100000000000000003";
const SLACK_OWNER = "UOWNER001";
const SLACK_TRUSTED = "UTRUST001";

describe("parseOwnerPrincipal / resolveInputAuthority", () => {
  const principal = parseOwnerPrincipal({
    ownerDiscordIds: ` ${OWNER} `,
    trustedDiscordIds: `${TRUSTED}; ${OWNER}`,
    ownerSlackIds: SLACK_OWNER,
    trustedSlackIds: `${SLACK_TRUSTED},`,
  });

  it("classifies owner, trusted and other per platform", () => {
    expect(resolveInputAuthority(principal, "discord", OWNER)).toBe("owner");
    expect(resolveInputAuthority(principal, "discord", TRUSTED)).toBe("trusted");
    expect(resolveInputAuthority(principal, "discord", OTHER)).toBe("other");
    expect(resolveInputAuthority(principal, "slack", SLACK_OWNER)).toBe("owner");
    expect(resolveInputAuthority(principal, "slack", SLACK_TRUSTED)).toBe("trusted");
  });

  it("prefers owner when an id is listed as both owner and trusted", () => {
    expect(resolveInputAuthority(principal, "discord", OWNER)).toBe("owner");
  });

  it("does not carry an owner across platforms", () => {
    expect(resolveInputAuthority(principal, "slack", OWNER)).toBe("other");
    expect(resolveInputAuthority(principal, "discord", SLACK_OWNER)).toBe("other");
  });

  it("treats an empty user id as other", () => {
    expect(resolveInputAuthority(principal, "discord", "  ")).toBe("other");
  });

  it("drops malformed ids instead of trusting them, and reports them", () => {
    const parsed = parseOwnerPrincipal({ ownerDiscordIds: `abc,${OWNER},12`, ownerSlackIds: "u-lower" });
    expect(ownerIdsOf(parsed, "discord")).toEqual([OWNER]);
    expect(ownerIdsOf(parsed, "slack")).toEqual([]);
    expect(parsed.rejected).toEqual([
      { field: "ownerDiscordIds", value: "abc" },
      { field: "ownerDiscordIds", value: "12" },
      { field: "ownerSlackIds", value: "u-lower" },
    ]);
  });

  it("binds a resolver and answers isOwnerBy, failing closed without a resolver", () => {
    const resolver = bindInputAuthority(principal);
    expect(resolver("discord", OWNER)).toBe("owner");
    expect(isOwnerBy(resolver, "discord", OWNER)).toBe(true);
    expect(isOwnerBy(resolver, "discord", TRUSTED)).toBe(false);
    expect(isOwnerBy(undefined, "discord", OWNER)).toBe(false);
  });
});

describe("unset principal (fail-closed)", () => {
  it("has no owner and classifies everyone as other", () => {
    expect(hasAnyOwner(NO_OWNER_PRINCIPAL)).toBe(false);
    expect(resolveInputAuthority(NO_OWNER_PRINCIPAL, "discord", OWNER)).toBe("other");
    expect(resolveInputAuthority(NO_OWNER_PRINCIPAL, "slack", SLACK_OWNER)).toBe("other");
  });
});

describe("env adapter", () => {
  it("reads only the four CONCORDIA_* variables", () => {
    const principal = readOwnerPrincipal({
      CONCORDIA_OWNER_DISCORD_IDS: OWNER,
      CONCORDIA_OWNER_SLACK_IDS: SLACK_OWNER,
      CONCORDIA_TRUSTED_INPUT_DISCORD_IDS: TRUSTED,
      CONCORDIA_TRUSTED_INPUT_SLACK_IDS: SLACK_TRUSTED,
    });
    expect(resolveInputAuthority(principal, "discord", OWNER)).toBe("owner");
    expect(resolveInputAuthority(principal, "slack", SLACK_OWNER)).toBe("owner");
    expect(resolveInputAuthority(principal, "discord", TRUSTED)).toBe("trusted");
    expect(resolveInputAuthority(principal, "slack", SLACK_TRUSTED)).toBe("trusted");
  });

  it("warns at startup when no owner is configured, and names bad ids by variable only", () => {
    const warn = vi.fn();
    const principal = loadOwnerPrincipal({ CONCORDIA_OWNER_DISCORD_IDS: "not-an-id" }, { warn });
    expect(hasAnyOwner(principal)).toBe(false);
    const messages = warn.mock.calls.map(([message]) => String(message));
    expect(messages.some((m) => m.includes("CONCORDIA_OWNER_DISCORD_IDS has an invalid user id"))).toBe(true);
    expect(messages.some((m) => m.includes("fail-closed"))).toBe(true);
    // 値そのものはログに出さない。
    expect(messages.some((m) => m.includes("not-an-id"))).toBe(false);
  });

  it("stays quiet when an owner is configured", () => {
    const warn = vi.fn();
    loadOwnerPrincipal({ CONCORDIA_OWNER_DISCORD_IDS: OWNER }, { warn });
    expect(warn).not.toHaveBeenCalled();
  });
});
