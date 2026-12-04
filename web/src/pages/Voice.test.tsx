// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { expect, it, vi } from "vitest";
import { Voice } from "./Voice.js";
import { useIoVoice } from "./voice/useIoVoice.js";

vi.mock("./voice/useIoVoice.js", () => ({ useIoVoice: vi.fn() }));

const status = {
  awake: true, microphone: true, speaker: true, audio_source: "remote" as const, avatar: "confirming" as const,
  proposal_id: "a3cee002-8e56-43ff-be4a-40567ec42a04",
  persona: { enabled: true, source: "histrio" as const, reason: "ok" }, wake_names: ["イオ"],
};

function mockVoice(overrides: Partial<ReturnType<typeof useIoVoice>> = {}) {
  const cancel = vi.fn(async () => undefined);
  vi.mocked(useIoVoice).mockReturnValue({
    start: async () => undefined, stop: () => undefined, cancel, started: true, starting: false, volume: 0.5,
    connected: true, avatar: "confirming", status, reason: null, proposal: status.proposal_id, ...overrides,
  });
  return cancel;
}

async function render() {
  const container = document.createElement("div");
  const root = createRoot(container);
  await act(async () => root.render(<Voice />));
  return { container, unmount: () => act(async () => root.unmount()) };
}

it("shows the avatar state and lets the operator cancel the proposal", async () => {
  const cancel = mockVoice();
  const { container, unmount } = await render();
  try {
    expect(container.querySelector('[role="status"]')?.textContent).toBe("確認しています");
    expect(container.querySelector('svg[role="img"]')?.getAttribute("aria-label")).toBe("イオ: 確認しています");
    expect(container.textContent).toContain("Histrio の人格");
    const button = Array.from(container.querySelectorAll("button")).find(item => item.textContent?.trim() === "やめる");
    await act(async () => button?.click());
    expect(cancel).toHaveBeenCalledTimes(1);
  } finally {
    await unmount();
  }
});

it("does not offer listening when Io uses its own devices", async () => {
  mockVoice({ started: false, avatar: "listening", proposal: null, status: { ...status, audio_source: "device" } });
  const { container, unmount } = await render();
  try {
    expect(container.textContent).toContain("この画面では話せません");
    const button = Array.from(container.querySelectorAll("button")).find(item => item.textContent?.trim() === "聞き取り開始");
    expect(button?.disabled).toBe(true);
  } finally {
    await unmount();
  }
});
