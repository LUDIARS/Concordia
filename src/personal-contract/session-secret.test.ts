import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import {
  generateSessionSecret,
  hashSessionSecret,
  OWNER_STAMP_VERIFIED_METADATA_KEY,
  readSessionSecretHash,
  resolveDirectSessionOwnerStamp,
  SESSION_SECRET_HASH_METADATA_KEY,
  stripSecretSessionMetadata,
  verifySessionSecret,
} from "./session-secret.js";

function makeRuntimeStamp(): string {
  return randomBytes(24).toString("hex");
}

describe("session-secret", () => {
  it("generates a 32-byte hex secret and SHA-256 hash without exposing plaintext in the hash", () => {
    const first = generateSessionSecret();
    const second = generateSessionSecret();

    expect(first.plaintext).toMatch(/^[0-9a-f]{64}$/);
    expect(first.hash).toMatch(/^[0-9a-f]{64}$/);
    expect(first.hash).not.toBe(first.plaintext);
    expect(first.hash).toBe(hashSessionSecret(first.plaintext));
    expect(second.plaintext).not.toBe(first.plaintext);
  });

  it("verifies presented secrets against metadata hash in constant time and fails closed otherwise", () => {
    const generated = generateSessionSecret();
    const wrong = generateSessionSecret().plaintext;
    const metadata = JSON.stringify({
      launch_origin: "self",
      [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash,
    });

    expect(verifySessionSecret(generated.plaintext, metadata)).toBe(true);
    expect(verifySessionSecret(` ${generated.plaintext} `, metadata)).toBe(true);
    expect(verifySessionSecret(wrong, metadata)).toBe(false);
    expect(verifySessionSecret("", metadata)).toBe(false);
    expect(verifySessionSecret(undefined, metadata)).toBe(false);
    expect(verifySessionSecret(generated.plaintext, null)).toBe(false);
    expect(verifySessionSecret(generated.plaintext, "{broken")).toBe(false);
    expect(verifySessionSecret(generated.plaintext, JSON.stringify({}))).toBe(false);
    expect(verifySessionSecret(generated.plaintext, JSON.stringify({ [SESSION_SECRET_HASH_METADATA_KEY]: "not-a-sha256" }))).toBe(false);
    expect(readSessionSecretHash(metadata)).toBe(generated.hash);
  });

  it("grants launch_origin=self and owner_stamp_verified=true only for direct sessions with a valid owner stamp", () => {
    const configured = makeRuntimeStamp();
    const wrong = makeRuntimeStamp();

    expect(resolveDirectSessionOwnerStamp({
      claimedLaunchOrigin: null,
      presentedStamp: configured,
      configuredStamp: configured,
    })).toEqual({ launchOrigin: "self", ownerStampVerified: true });

    // Cc spawn 由来の launchOrigin があるセッションは owner stamp で上書きしない。
    expect(resolveDirectSessionOwnerStamp({
      claimedLaunchOrigin: "self-automation",
      presentedStamp: configured,
      configuredStamp: configured,
    })).toBeNull();

    expect(resolveDirectSessionOwnerStamp({
      claimedLaunchOrigin: undefined,
      presentedStamp: wrong,
      configuredStamp: configured,
    })).toBeNull();

    expect(resolveDirectSessionOwnerStamp({
      claimedLaunchOrigin: undefined,
      presentedStamp: configured,
      configuredStamp: null,
    })).toBeNull();
  });

  it("strips session_secret_hash from serialized metadata while keeping other fields intact", () => {
    const generated = generateSessionSecret();
    const original = {
      launch_origin: "self",
      [OWNER_STAMP_VERIFIED_METADATA_KEY]: true,
      [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash,
    };

    const stripped = stripSecretSessionMetadata(original);
    expect(stripped).toEqual({
      launch_origin: "self",
      [OWNER_STAMP_VERIFIED_METADATA_KEY]: true,
    });
    expect(SESSION_SECRET_HASH_METADATA_KEY in stripped).toBe(false);
    // 元のオブジェクトを破壊しない。
    expect(original[SESSION_SECRET_HASH_METADATA_KEY]).toBe(generated.hash);
  });
});
