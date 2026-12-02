// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { expect, it, vi } from "vitest";
import { Voice } from "./Voice.js";
import { useVoiceSession } from "./voice/useVoiceSession.js";

vi.mock("./voice/useVoiceSession.js", () => ({ useVoiceSession: vi.fn() }));

it("shows the confirmation countdown and lets the operator cancel", async () => {
  const cancel = vi.fn(async () => undefined);
  vi.mocked(useVoiceSession).mockReturnValue({
    start: async () => undefined, stop: () => undefined, cancel, started: true, starting: false,
    volume: 0.5, history: ["依頼を出します。"], proposal: { id: "id", body: "画面に件数を出す", project: "Cc", confirm_at: 1000 },
    seconds: 4, phase: "待機", status: null, connecting: false, reason: null, mode: "ブラウザ",
  });
  const container = document.createElement("div");
  const root = createRoot(container);
  try {
    await act(async () => root.render(<Voice />));
    expect(container.querySelector('[role="status"]')?.textContent).toBe("確認中 4 秒");
    expect(container.textContent).toContain("画面に件数を出す");
    const button = Array.from(container.querySelectorAll("button")).find(item => item.textContent?.trim() === "やめる");
    await act(async () => button?.click());
    expect(cancel).toHaveBeenCalledTimes(1);
  } finally {
    await act(async () => root.unmount());
  }
});
