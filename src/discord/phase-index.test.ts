import { describe, expect, it, vi } from "vitest";
import { recordPlanCardMessageId, recordQuestionCardMessageId } from "./phase-index.js";

describe("phase-index message id recording", () => {
  it("records the plan card message id into session metadata", async () => {
    const mergeMetadata = vi.fn();
    await recordPlanCardMessageId({ mergeMetadata }, "session-1", "msg-plan", { warn: vi.fn() });
    expect(mergeMetadata).toHaveBeenCalledWith("session-1", { discord_plan_message_id: "msg-plan" });
  });

  it("records the question card message id into session metadata", async () => {
    const mergeMetadata = vi.fn();
    await recordQuestionCardMessageId({ mergeMetadata }, "session-1", "msg-question", { warn: vi.fn() });
    expect(mergeMetadata).toHaveBeenCalledWith("session-1", { discord_question_message_id: "msg-question" });
  });

  it("does nothing when the message id is missing (post failed)", async () => {
    const mergeMetadata = vi.fn();
    const log = { warn: vi.fn() };
    await recordPlanCardMessageId({ mergeMetadata }, "session-1", null, log);
    await recordQuestionCardMessageId({ mergeMetadata }, "session-1", undefined, log);
    expect(mergeMetadata).not.toHaveBeenCalled();
  });

  it("keeps an already-posted card successful when metadata recording fails", async () => {
    const log = { warn: vi.fn() };
    const mergeMetadata = vi.fn(() => { throw new Error("db unavailable"); });

    await recordQuestionCardMessageId({ mergeMetadata }, "session-1", "msg-question", log); // 例外を投げずに終わること
    expect(log.warn).toHaveBeenCalledWith(expect.stringContaining("db unavailable"));
  });
});
