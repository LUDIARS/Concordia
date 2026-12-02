import { expect, it } from "vitest";
import { DESK_BODY_MAX_CHARS } from "../desk/desk-request-policy.js";
import { parseBuddyReply } from "./buddy-policy.js";

it("accepts strict JSON and clips the spoken response by Unicode characters", () => {
  const say = "あ😀".repeat(80);
  expect(parseBuddyReply(JSON.stringify({ say, action: "none" })))
    .toEqual({ say: "あ😀".repeat(60), action: "none" });
});

it("rejects malformed, unrecognized, or invalid proposals", () => {
  for (const output of [
    "{", '{"say":"了解","action":"run"}', '{"say":"了解","action":"none","request":{"body":"作業"}}',
    '{"say":"了解","action":"propose_request","request":{"body":" "}}',
    JSON.stringify({ say: "了解", action: "propose_request", request: { body: "あ".repeat(DESK_BODY_MAX_CHARS + 1) } }),
  ]) expect(parseBuddyReply(output)).toBeNull();
});
