// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { MemoryRouter } from "react-router-dom";
import { afterEach, describe, expect, it, vi } from "vitest";
import { RelayHealthSection } from "./RelayHealthSection.js";

afterEach(() => { vi.unstubAllGlobals(); });

function payload(sessions: unknown[], summary = { ok: 0, pending: 0, stalled: 0 }) {
  return { generatedAt: 10_000, graceSec: 180, windowSec: 21_600, summary, sessions, totals: [] };
}

async function render(body: unknown, status = 200): Promise<HTMLElement> {
  vi.stubGlobal("fetch", vi.fn(async () => new Response(JSON.stringify(body), { status })));
  const container = document.createElement("div");
  document.body.append(container);
  await act(async () => {
    createRoot(container).render(<MemoryRouter><RelayHealthSection /></MemoryRouter>);
  });
  return container;
}

describe("relay health section", () => {
  it("lists a stalled session with its count, age and reason category", async () => {
    const container = await render(payload([
      {
        sessionId: "lictor-0d421f88-c4f3", channelId: "c", state: "stalled", undelivered: 12, oldestUndeliveredId: 1,
        oldestUndeliveredTs: 10_000 - 600, skippedBeforeDelivery: 0, lastDeliveredTs: null, drops: [],
        likelyReasons: ["unknown_no_drop_record"],
      },
    ], { ok: 3, pending: 0, stalled: 1 }));
    const text = container.textContent ?? "";
    expect(text).toContain("停止 1 / 猶予内 0 / 正常 3");
    expect(text).toContain("0d421f88");
    expect(text).toContain("未配達 12 件");
    expect(text).toContain("最古 10 分前");
    expect(text).toContain("unknown_no_drop_record");
  });

  it("says nothing is stalled when every session is ok and does not list ok sessions", async () => {
    const container = await render(payload([
      { sessionId: "lictor-aaaaaaaa", channelId: "c", state: "ok", undelivered: 0, oldestUndeliveredId: null, oldestUndeliveredTs: null,
        skippedBeforeDelivery: 0, lastDeliveredTs: 5, drops: [], likelyReasons: [] },
    ], { ok: 1, pending: 0, stalled: 0 }));
    const text = container.textContent ?? "";
    expect(text).toContain("止まっているセッションはありません");
    expect(text).not.toContain("aaaaaaaa");
  });

  it("shows an error instead of an empty list when the request fails", async () => {
    const container = await render({ error: "boom" }, 500);
    expect(container.textContent ?? "").toContain("配達の状態を取得できません");
  });
});
