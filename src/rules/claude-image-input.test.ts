import { expect, it } from "vitest";
import { claudeImageInput, claudeImageResult } from "./claude-image-input.js";

it("encodes text and image bytes as a single user frame", () => {
  expect(JSON.parse(claudeImageInput("投稿\n資料", [{ mediaType: "image/jpeg", data: "aW1hZ2U=" }])).message)
    .toEqual({ role: "user", content: [
      { type: "text", text: "投稿\n資料" },
      { type: "image", source: { type: "base64", media_type: "image/jpeg", data: "aW1hZ2U=" } },
    ] });
});

it("uses only the terminal result and reports explicit image capability errors", () => {
  expect(claudeImageResult('{"type":"assistant","result":"ignored"}\n{"type":"result","subtype":"success","result":"要約"}\n', ""))
    .toEqual({ ok: true, stdout: "要約" });
  expect(claudeImageResult('{"type":"result","subtype":"error_during_execution","errors":["model does not support image input"]}', ""))
    .toEqual({ ok: false, stdout: "", imageInputUnavailable: true });
  expect(claudeImageResult("", "temporary network error")).toEqual({ ok: false, stdout: "" });
});
