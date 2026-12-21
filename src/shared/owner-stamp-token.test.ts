import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import {
  OWNER_STAMP_TOKEN_ENV,
  OWNER_STAMP_TOKEN_MIN_LENGTH,
  ownerStampVerified,
  takeOwnerStampTokenFromEnv,
} from "./owner-stamp-token.js";

function makeRuntimeToken(bytes = 24): string {
  return randomBytes(bytes).toString("hex");
}

describe("owner-stamp-token", () => {
  it("extracts a valid token from env and removes all case-variant copies", () => {
    const token = makeRuntimeToken();
    const env: NodeJS.ProcessEnv = {
      [OWNER_STAMP_TOKEN_ENV]: `  ${token}  `,
      concordia_owner_stamp: "duplicate-copy-ignored-and-removed",
      UNRELATED: "keep",
    };
    expect(takeOwnerStampTokenFromEnv(env)).toBe(token);
    expect(env[OWNER_STAMP_TOKEN_ENV]).toBeUndefined();
    expect(env.concordia_owner_stamp).toBeUndefined();
    expect(env.UNRELATED).toBe("keep");
  });

  it("treats missing, blank, or short tokens (<32 chars) as unset and still clears env", () => {
    const shortToken = "s".repeat(OWNER_STAMP_TOKEN_MIN_LENGTH - 1);
    const env: NodeJS.ProcessEnv = { [OWNER_STAMP_TOKEN_ENV]: shortToken };
    expect(takeOwnerStampTokenFromEnv(env)).toBeNull();
    expect(env[OWNER_STAMP_TOKEN_ENV]).toBeUndefined();
    expect(takeOwnerStampTokenFromEnv({})).toBeNull();
  });

  it("verifies only constant-time matching tokens of at least 32 characters", () => {
    const configured = makeRuntimeToken();
    const other = makeRuntimeToken();
    const shortConfigured = "a".repeat(OWNER_STAMP_TOKEN_MIN_LENGTH - 1);

    expect(ownerStampVerified(configured, configured)).toBe(true);
    expect(ownerStampVerified(` ${configured} `, configured)).toBe(true);
    expect(ownerStampVerified(other, configured)).toBe(false);
    expect(ownerStampVerified("", configured)).toBe(false);
    expect(ownerStampVerified(undefined, configured)).toBe(false);
    expect(ownerStampVerified(configured, null)).toBe(false);
    expect(ownerStampVerified(shortConfigured, shortConfigured)).toBe(false);
  });
});
