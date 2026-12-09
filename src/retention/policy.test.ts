import { describe, expect, it } from "vitest";

import { DEFAULT_RETENTION_POLICY, RetentionPolicyError, resolveRetentionPolicy, retentionCutoffMs } from "./policy.js";

describe("resolveRetentionPolicy", () => {
  it("uses short defaults: 30 days for anything with a body, 180 days for body-less audit rows", () => {
    expect(resolveRetentionPolicy({})).toEqual(DEFAULT_RETENTION_POLICY);
    expect(DEFAULT_RETENTION_POLICY).toEqual({
      logArchiveDays: 30, channelArchiveDays: 30, humanMessageBodyDays: 30, deliveredInputBodyDays: 3, personalMetadataDays: 180,
      oneShotPromptDays: 30, oneShotAuditDays: 180, policyViolationBlockDays: 365,
    });
  });

  it("reads each period from its env and treats blank values as unset", () => {
    expect(resolveRetentionPolicy({
      CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS: "14",
      CONCORDIA_CHANNEL_ARCHIVE_RETENTION_DAYS: " 7 ",
      CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS: "",
      CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS: "10",
      CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS: "90",
      CONCORDIA_DELIVERED_INPUT_BODY_RETENTION_DAYS: "1",
      CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "60",
      CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS: "730",
    })).toEqual({
      logArchiveDays: 14, channelArchiveDays: 7, humanMessageBodyDays: 30, deliveredInputBodyDays: 1, personalMetadataDays: 60,
      oneShotPromptDays: 10, oneShotAuditDays: 90, policyViolationBlockDays: 730,
    });
  });

  it.each(["0", "-1", "1.5", "thirty"])("rejects %s instead of silently falling back to the default", (value) => {
    expect(() => resolveRetentionPolicy({ CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS: value })).toThrow(RetentionPolicyError);
  });

  it("rejects an audit period shorter than the prompt period", () => {
    expect(() => resolveRetentionPolicy({
      CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS: "60", CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS: "30",
    })).toThrow(/must not be shorter/);
  });

  it("rejects a metadata period shorter than the body period", () => {
    expect(() => resolveRetentionPolicy({
      CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS: "60", CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS: "30",
    })).toThrow(/CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS/);
  });
});

describe("retentionCutoffMs", () => {
  it("returns the instant that is exactly the given days before now", () => {
    const now = Date.UTC(2026, 11, 6);
    expect(retentionCutoffMs(now, 30)).toBe(Date.UTC(2026, 10, 6));
  });
});
