import { expect, it } from "vitest";
import { voiceNotices } from "./notices.js";

it("uses an inclusive cursor across all events sharing a timestamp and deduplicates card joins", () => {
  const row = { id: "request", request_key: "web:voice-a3cee002-8e56-43ff-be4a-40567ec42a04", body: "作業",
    state: "finished", created_at: 10, updated_at: 20 };
  const card = { id: "card", requestId: row.id, raised_at: 20, summary: "確認" };
  const result = voiceNotices([row, { ...row, id: "web", request_key: "web:ordinary" }], [card, card], 0);
  expect(result.cursor).toBe(20);
  expect(result.notices.map(notice => notice.kind)).toEqual(["accepted", "card_opened", "finished"]);
  expect(voiceNotices([row], [card], result.cursor)).toEqual({ notices: [], cursor: 20 });
});
