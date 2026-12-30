// @vitest-environment jsdom
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { api } from "../../../api.js";
import { AutoLoopSection } from "./AutoLoopSection.js";

vi.mock("../../../api.js", () => ({ api: {
  autoLoopStatus: vi.fn(), setAutoLoopProject: vi.fn(), setAutoLoopCategory: vi.fn(), setAutoLoopStampede: vi.fn(),
  releaseAutoLoopClaim: vi.fn(),
} }));

describe("AutoLoopSection", () => {
  it("renders counts and reloads both persisted toggles", async () => {
    let projectEnabled = false;
    let categoryEnabled = false;
    let stampede = false;
    const counts = { waiting: 1, processing: 2, humanReply: 3, implementedReview: 4, failed: 5, timedOut: 6 };
    vi.mocked(api.autoLoopStatus).mockImplementation(async () => ({
      projects: [
        { code: "Cc", project: "Concordia", enabled: projectEnabled, counts },
        { code: "Ai", project: "Amicii", enabled: false, counts },
      ],
      categories: [{ label: "運用改善", enabled: categoryEnabled, available: true, counts }],
      stampede, totals: counts, slots: { used: 2, limit: stampede ? 5 : 3 }, reportTime: "04:00", timeZone: "Asia/Tokyo",
      tasksState: "ready", categoriesState: "ready", effective: { running: false, reasons: [] },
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

  it("switches stampede mode and shows it after reload", async () => {
    let stampede = false;
    const counts = { waiting: 0, processing: 0, humanReply: 0, implementedReview: 0, failed: 0, timedOut: 0 };
    vi.mocked(api.autoLoopStatus).mockImplementation(async () => ({
      projects: [], categories: [], stampede, totals: counts, slots: { used: 0, limit: stampede ? 5 : 3 },
      reportTime: "04:00", timeZone: "Asia/Tokyo", tasksState: "ready", categoriesState: "ready", effective: { running: false, reasons: [] },
    }));
    vi.mocked(api.setAutoLoopStampede).mockImplementation(async (enabled) => {
      stampede = enabled;
      return { stampede: enabled };
    });
    const view = render(<AutoLoopSection />);
    const toggle = await screen.findByRole<HTMLInputElement>("checkbox", { name: "スタンピードモード" });
    expect(toggle.checked).toBe(false);
    fireEvent.click(toggle);
    await waitFor(() => expect(toggle.checked).toBe(true));
    expect(api.setAutoLoopStampede).toHaveBeenCalledWith(true);
    view.unmount();
    render(<AutoLoopSection />);
    expect((await screen.findByRole<HTMLInputElement>("checkbox", { name: "スタンピードモード" })).checked).toBe(true);
    expect(await screen.findByText("同時処理 0 / 5 件")).toBeDefined();
  });

  it("Nexus が回すときは読むだけにして、結果の分からない作業だけを、確かめてから空ける", async () => {
    const counts = { waiting: 1, processing: 2, humanReply: 0, implementedReview: 0, failed: 0, timedOut: 0 };
    const site = { receivedAt: "2026-12-25T03:00:00Z", stampede: false, slots: { used: 1, limit: 3 } };
    vi.mocked(api.autoLoopStatus).mockResolvedValue({
      projects: [{ code: "Cc", project: "Concordia", enabled: true, counts }], categories: [{ label: "運用改善", enabled: false, available: true, counts }],
      stampede: false, totals: counts, slots: { used: 1, limit: 3 }, reportTime: "04:00", timeZone: "Asia/Tokyo", tasksState: "stale", categoriesState: "stale",
      effective: { running: false, reasons: [{ code: "no_report", text: "オートループの状況を知らせている Nexus がありません。" }] }, managedBy: "nexus",
      sites: [
        { ...site, siteId: "site-a", siteName: "机のPC", state: "reporting", running: true, stopReasons: [] },
        { ...site, siteId: "site-b", siteName: null, state: "reporting", running: false, stopReasons: [{ code: "switched_off", text: "Nexus のオートループは OFF です。" }] },
        { ...site, siteId: "site-c", siteName: "古いPC", state: "unknown", running: false, stopReasons: [] },
      ],
      claims: [
        { siteId: "site-a", claimId: "a-1", reference: "actio:1", project: "Cc", state: "held", releasable: false, claimedAt: "2026-12-25T03:00:00Z" },
        { siteId: "site-c", claimId: "c-1", reference: "actio:2", project: "Cc", state: "unknown", releasable: true, claimedAt: "2026-12-25T03:00:00Z" },
      ],
    });
    vi.mocked(api.releaseAutoLoopClaim).mockResolvedValue({ ok: true });
    render(<AutoLoopSection />);
    for (const name of ["[Cc] Concordia", "運用改善", "スタンピードモード"]) expect((await screen.findByRole<HTMLInputElement>("checkbox", { name })).disabled).toBe(true);
    expect(screen.queryByText(/下の切り替えは保存した設定です/)).toBeNull();
    expect(screen.getByText("机のPC: ON (処理中 1 / 3 件)")).toBeDefined();
    expect(screen.getByText("site-b: OFF: Nexus のオートループは OFF です。")).toBeDefined();
    expect(screen.getByText(/^古いPC: 不明/)).toBeDefined();
    const button = screen.getByRole("button", { name: "この作業を空ける" });
    const confirm = vi.spyOn(window, "confirm").mockReturnValue(false);
    fireEvent.click(button);
    expect(api.releaseAutoLoopClaim).not.toHaveBeenCalled();
    confirm.mockReturnValue(true);
    fireEvent.click(button);
    await waitFor(() => expect(screen.queryByText(/actio:2/)).toBeNull());
    expect(api.releaseAutoLoopClaim).toHaveBeenCalledWith("site-c", "c-1");
    expect(screen.getByText(/actio:1/)).toBeDefined();
  });
});
