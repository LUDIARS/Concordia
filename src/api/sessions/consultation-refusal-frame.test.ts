import { describe, expect, it } from "vitest";
import { buildConsultationRefusalFrame, CONSULTATION_REFUSAL_TEXT } from "./consultation-refusal-frame.js";
import { projectEvent, ToolUseDedupeContext } from "../../messages/project.js";
import { shouldRelaySessionMessage } from "../../platform/relay-output-filter.js";
import { isTranscriptCompletion } from "../../platform/transcript-completion.js";

/** 相談課の出力方針 (FINAL ANSWER だけを相談面へ出す)。 */
const CONSULT_POLICY = { intermediate: false, injectTranscript: false };

const secret = "private-content";

function relayedToConsultThread(frame: ReturnType<typeof buildConsultationRefusalFrame>): boolean {
  const messages = projectEvent(
    { type: "transcript.frame", target_session_id: "s", seq: 1, kind: frame.kind, payload: frame.payload, ts: 1 },
    new ToolUseDedupeContext(),
  );
  expect(messages).toHaveLength(1);
  const message = messages[0]!;
  if (message.op !== "create") throw new Error("refusal must create a message");
  return shouldRelaySessionMessage(message, CONSULT_POLICY);
}

describe("buildConsultationRefusalFrame", () => {
  it.each([
    ["commentary text", "text", { role: "assistant", text: secret, phase: "commentary" }],
    ["text without phase", "text", { role: "assistant", text: secret }],
    ["non-assistant text claiming final_answer", "text", { role: "system", text: secret, phase: "final_answer" }],
    ["thinking", "thinking", { text: secret }],
    ["tool use", "tool-use", { name: "Read", input_preview: secret }],
    ["tool result", "tool-result", { preview: secret, phase: "final_answer" }],
    ["image", "image", { data: secret }],
    ["empty payload", "text", null],
  ])("marks a blocked %s as commentary that neither reaches the thread nor ends the turn", (_label, kind, payload) => {
    const frame = buildConsultationRefusalFrame(kind, payload);

    expect(frame).toEqual({ kind: "text", payload: { role: "assistant", text: CONSULTATION_REFUSAL_TEXT, phase: "commentary" } });
    expect(relayedToConsultThread(frame)).toBe(false);
    expect(isTranscriptCompletion(frame.kind, frame.payload)).toBe(false);
  });

  it.each([
    ["final answer", "text", { role: "assistant", text: secret, phase: "final_answer" }],
    ["summary", "summary", { summary: secret }],
  ])("keeps a blocked %s as a visible final answer", (_label, kind, payload) => {
    const frame = buildConsultationRefusalFrame(kind, payload);

    expect(frame.payload.phase).toBe("final_answer");
    expect(relayedToConsultThread(frame)).toBe(true);
    expect(isTranscriptCompletion(frame.kind, frame.payload)).toBe(true);
    expect(JSON.stringify(frame)).not.toContain(secret);
  });
});
