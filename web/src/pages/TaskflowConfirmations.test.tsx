// @vitest-environment jsdom
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { MemoryRouter } from "react-router-dom";
import { expect, it, vi } from "vitest";
import { api, type ConfirmationItem } from "../api.js";
import { TaskflowConfirmations } from "./TaskflowConfirmations.js";

it("submits only explicitly selected rows with the displayed revisions", async () => {
  const date = "2026-12-03";
  const items: ConfirmationItem[] = ["1", "2", "3"].map(taskId => ({
    taskId, title: `[確認] Cc #${taskId}`, revision: taskId.repeat(64), prs: [],
    outcome: null, actor: null, at: null, note: null, decisionId: null,
  }));
  vi.spyOn(api, "confirmationSheet").mockResolvedValue({ sheet: {
    date, discoveryFailed: false, pageSize: 25, status: "ready", projects: [
      { id: 10, name: "Cc", total: 3, unknown: 0, queued: 0, error: null },
      { id: 11, name: "At", total: 0, unknown: 0, queued: 0, error: "unavailable" },
    ],
  } });
  vi.spyOn(api, "confirmationPage").mockResolvedValue({ items });
  const submit = vi.spyOn(api, "submitConfirmations").mockResolvedValue({ accepted: 2, skipped: 0 });
  const view = render(<MemoryRouter initialEntries={[`/taskflow/confirmations?date=${date}`]}><TaskflowConfirmations /></MemoryRouter>);
  try {
    fireEvent.change(await screen.findByLabelText("[確認] Cc #1 の確認結果"), { target: { value: "confirmed" } });
    fireEvent.change(screen.getByLabelText("[確認] Cc #2 の確認結果"), { target: { value: "problem" } });
    const button = screen.getByRole("button", { name: "2 件の確認結果を送信" }) as HTMLButtonElement;
    expect(button.disabled).toBe(true);
    fireEvent.change(screen.getByLabelText("問題のメモ"), { target: { value: "表示が崩れる" } });
    expect(button.disabled).toBe(false);
    fireEvent.click(button);
    await waitFor(() => expect(submit).toHaveBeenCalledExactlyOnceWith(date, 10, [
      { taskId: "1", revision: "1".repeat(64), action: "confirmed", note: "" },
      { taskId: "2", revision: "2".repeat(64), action: "problem", note: "表示が崩れる" },
    ]));
    expect(await screen.findByText("2 件を受け付けました。")).toBeTruthy();
    expect(screen.getByText("At · 取得不可")).toBeTruthy();
  } finally {
    view.unmount();
    vi.restoreAllMocks();
  }
});
