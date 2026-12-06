import { describe, expect, it } from "vitest";
import { consultFetchLinkScript } from "./consult-fetch-link.js";

describe("consult fetch-link", () => {
  it("取得スクリプトは相談フォルダの _source/tools/fetch-link (前方スラッシュ)", () => {
    expect(consultFetchLinkScript("E:\\Document\\Consult")).toBe("E:/Document/Consult/_source/tools/fetch-link/fetch-link.mjs");
  });
});
