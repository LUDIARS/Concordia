import { describe, expect, it } from "vitest";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { TRIAGE_QUESTION_OWNER } from "../taskflow/triage-runtime.js";
import { mayAnswerQuestion } from "./question-authorization.js";

const OWNER = "100000000000000001";
const TRUSTED = "100000000000000002";
const OTHER = "100000000000000003";

const judges = {
  isOwnerUser: (userId: string) => userId === OWNER,
  canManageAutoLoop: (userId: string) => userId === OWNER,
};

const attempt = (userId: string, over: Partial<Parameters<typeof mayAnswerQuestion>[0]> = {}) => ({
  questionSessionId: "session-1",
  questionChannelId: "channel-1",
  userId,
  channelId: "channel-1",
  ...over,
});

describe("mayAnswerQuestion", () => {
  it("lets only the owner answer a normal session's question", () => {
    expect(mayAnswerQuestion(attempt(OWNER), judges)).toBe(true);
    expect(mayAnswerQuestion(attempt(TRUSTED), judges)).toBe(false);
    expect(mayAnswerQuestion(attempt(OTHER), judges)).toBe(false);
    expect(mayAnswerQuestion(attempt(""), judges)).toBe(false);
  });

  it("refuses everyone when no owner judge is wired (fail-closed)", () => {
    expect(mayAnswerQuestion(attempt(OWNER), {})).toBe(false);
  });

  it("requires the auto-loop manager and the question's own channel for auto-loop questions", () => {
    const auto = { questionSessionId: AUTO_LOOP_QUESTION_OWNER };
    expect(mayAnswerQuestion(attempt(OWNER, auto), judges)).toBe(true);
    expect(mayAnswerQuestion(attempt(OWNER, { ...auto, channelId: "elsewhere" }), judges)).toBe(false);
    expect(mayAnswerQuestion(attempt(OTHER, auto), judges)).toBe(false);
  });

  it("requires an enabled triage, the manager and the question's channel for triage questions", () => {
    const triage = { questionSessionId: TRIAGE_QUESTION_OWNER };
    const on = { ...judges, canRunTriage: () => true };
    expect(mayAnswerQuestion(attempt(OWNER, triage), on)).toBe(true);
    expect(mayAnswerQuestion(attempt(OWNER, triage), { ...judges, canRunTriage: () => false })).toBe(false);
    expect(mayAnswerQuestion(attempt(OWNER, triage), judges)).toBe(false);
    expect(mayAnswerQuestion(attempt(OTHER, triage), on)).toBe(false);
    expect(mayAnswerQuestion(attempt(OWNER, { ...triage, channelId: "elsewhere" }), on)).toBe(false);
  });
});
