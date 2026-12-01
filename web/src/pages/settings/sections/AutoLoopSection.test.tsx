// @vitest-environment jsdom
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { api } from "../../../api.js";
import { AutoLoopSection } from "./AutoLoopSection.js";

vi.mock("../../../api.js", () => ({ api: {
  autoLoopStatus: vi.fn(), setAutoLoopProject: vi.fn(), setAutoLoopCategory: vi.fn(),
} }));

describe("AutoLoopSection", () => {
  it("renders counts and reloads both persisted toggles", async () => {
    let projectEnabled = false;
    let categoryEnabled = false;
    const counts = { waiting: 1, processing: 2, humanReply: 3, implementedReview: 4, failed: 5 };
    vi.mocked(api.autoLoopStatus).mockImplementation(async () => ({
      projects: [
        { code: "Cc", project: "Concordia", enabled: projectEnabled, counts },
        { code: "Ai", project: "Amicii", enabled: false, counts },
      ],
      categories: [{ label: "運用改善", enabled: categoryEnabled, available: true, counts }],
      totals: counts, slots: { used: 2, limit: 3 }, reportTime: "04:00", timeZone: "Asia/Tokyo",
      tasksState: "ready", categoriesState: "ready",
    }));
    vi.mocked(api.setAutoLoopProject).mockImplementation(async (code, enabled) => {
      projectEnabled = enabled;
      return { code, enabled };
    });
    vi.mocked(api.setAutoLoopCategory).mockImplementation(async (label, enabled) => {
      categoryEnabled = enabled;
      return { label, enabled };
    });
    const view = render(<AutoLoopSection />);
    const concordia = await screen.findByRole<HTMLInputElement>("checkbox", { name: "[Cc] Concordia" });
    fireEvent.click(concordia);
    await waitFor(() => expect(concordia.checked).toBe(true));
    expect(api.setAutoLoopProject).toHaveBeenCalledWith("Cc", true);
    const category = screen.getByRole<HTMLInputElement>("checkbox", { name: "運用改善" });
    fireEvent.click(category);
    await waitFor(() => expect(category.checked).toBe(true));
    expect(api.setAutoLoopCategory).toHaveBeenCalledWith("運用改善", true);
    view.unmount();
    render(<AutoLoopSection />);
    expect((await screen.findByRole<HTMLInputElement>("checkbox", { name: "[Cc] Concordia" })).checked).toBe(true);
    expect(screen.getByRole<HTMLInputElement>("checkbox", { name: "運用改善" }).checked).toBe(true);
    expect(screen.getByRole<HTMLInputElement>("checkbox", { name: "[Ai] Amicii" }).checked).toBe(false);
    expect(screen.getByText("同時処理 2 / 3 件")).toBeDefined();
    expect(screen.getByText("今日の日報 04:00 JST")).toBeDefined();
    expect(screen.getAllByText("実装済み判定の確認待ち")).toHaveLength(4);
    expect(screen.queryByText("完了")).toBeNull();
  });
});
