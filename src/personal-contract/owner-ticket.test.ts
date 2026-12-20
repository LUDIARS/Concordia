import { describe, expect, it } from "vitest";
import {
  evidenceAllowedForIssuedVia,
  InvalidOwnerTicketInputError,
  isValidOwnerTicketId,
  normalizeIssueOwnerTicketInput,
  OWNER_TICKET_EVIDENCES,
  OWNER_TICKET_ID_METADATA_KEY,
  OWNER_TICKET_ISSUED_VIA,
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketNotFoundError,
  OwnerTicketUnavailableError,
} from "./owner-ticket.js";

describe("owner-ticket domain (CC-UL-INV-02/05/10)", () => {
  it("入口ごとの許可される証拠の組を厳密に判定する", () => {
    expect(OWNER_TICKET_ISSUED_VIA).toEqual([
      "web-instruction",
      "widget-instruction",
      "remote-instruction",
      "card-approval",
    ]);
    expect(OWNER_TICKET_EVIDENCES).toEqual([
      "admin-token",
      "widget-caller+owner-device",
      "remote-caller-token",
    ]);
    expect(evidenceAllowedForIssuedVia("web-instruction", "admin-token")).toBe(true);
    expect(evidenceAllowedForIssuedVia("card-approval", "admin-token")).toBe(true);
    expect(evidenceAllowedForIssuedVia("widget-instruction", "widget-caller+owner-device")).toBe(true);
    expect(evidenceAllowedForIssuedVia("remote-instruction", "remote-caller-token")).toBe(true);

    expect(evidenceAllowedForIssuedVia("web-instruction", "widget-caller+owner-device")).toBe(false);
    expect(evidenceAllowedForIssuedVia("web-instruction", "remote-caller-token")).toBe(false);
    expect(evidenceAllowedForIssuedVia("card-approval", "widget-caller+owner-device")).toBe(false);
    expect(evidenceAllowedForIssuedVia("card-approval", "remote-caller-token")).toBe(false);
    expect(evidenceAllowedForIssuedVia("widget-instruction", "admin-token")).toBe(false);
    expect(evidenceAllowedForIssuedVia("widget-instruction", "remote-caller-token")).toBe(false);
    expect(evidenceAllowedForIssuedVia("remote-instruction", "admin-token")).toBe(false);
    expect(evidenceAllowedForIssuedVia("remote-instruction", "widget-caller+owner-device")).toBe(false);
  });

  it("券 ID の形式を検証し、空・空白・不正形式を拒否する", () => {
    expect(isValidOwnerTicketId("ot_550e8400-e29b-41d4-a716-446655440000")).toBe(true);
    expect(isValidOwnerTicketId("ot_12345678")).toBe(true);
    expect(isValidOwnerTicketId("")).toBe(false);
    expect(isValidOwnerTicketId("   ")).toBe(false);
    expect(isValidOwnerTicketId("ot_short")).toBe(false);
    expect(isValidOwnerTicketId("ticket-12345678")).toBe(false);
    expect(isValidOwnerTicketId(" ot_12345678 ")).toBe(false);
    expect(isValidOwnerTicketId("ot_12345678\n")).toBe(false);
    expect(isValidOwnerTicketId(null)).toBe(false);
    expect(isValidOwnerTicketId(undefined)).toBe(false);
  });

  it("入力を正規化し、入口と証拠の不一致や空値を拒否する", () => {
    expect(normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: " owner ",
      proposalId: " prop-1 ",
      requestId: " req-1 ",
      project: " Cc ",
      nowMs: 1700000000123.9,
    })).toEqual({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-1",
      requestId: "req-1",
      project: "Cc",
      nowMs: 1700000000123,
    });

    expect(normalizeIssueOwnerTicketInput({
      issuedVia: "widget-instruction",
      evidence: "widget-caller+owner-device",
      issuedBy: "owner",
      proposalId: "prop-2",
      requestId: "req-2",
      project: "   ",
    }).project).toBeNull();

    expect(normalizeIssueOwnerTicketInput({
      issuedVia: "remote-instruction",
      evidence: "remote-caller-token",
      issuedBy: "owner:dots",
      proposalId: "prop-remote-1",
      requestId: "req-remote-1",
      project: "Cc",
    })).toMatchObject({
      issuedVia: "remote-instruction",
      evidence: "remote-caller-token",
      issuedBy: "owner:dots",
      proposalId: "prop-remote-1",
      requestId: "req-remote-1",
      project: "Cc",
    });

    expect(() => normalizeIssueOwnerTicketInput({
      issuedVia: "remote-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-remote-bad",
      requestId: "req-remote-bad",
    })).toThrow(InvalidOwnerTicketInputError);

    expect(() => normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "remote-caller-token",
      issuedBy: "owner",
      proposalId: "prop-web-bad",
      requestId: "req-web-bad",
    })).toThrow(InvalidOwnerTicketInputError);

    expect(() => normalizeIssueOwnerTicketInput({
      issuedVia: "card-approval",
      evidence: "widget-caller+owner-device",
      issuedBy: "owner",
      proposalId: "prop-3",
      requestId: "req-3",
    })).toThrow(InvalidOwnerTicketInputError);

    expect(() => normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "   ",
      proposalId: "prop-3",
      requestId: "req-3",
    })).toThrow(InvalidOwnerTicketInputError);

    expect(() => normalizeIssueOwnerTicketInput({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-3",
      requestId: "req\n3",
    })).toThrow(InvalidOwnerTicketInputError);
  });

  it("定数とエラーコードが設計どおりである", () => {
    expect(OWNER_TICKET_ID_METADATA_KEY).toBe("owner_ticket_id");
    expect(OWNER_TICKET_UNAVAILABLE_ERROR).toBe("owner_ticket_unavailable");
    expect(new OwnerTicketUnavailableError().code).toBe("owner_ticket_unavailable");
    expect(new OwnerTicketNotFoundError("ot_missing01").code).toBe("owner_ticket_not_found");
  });
});
