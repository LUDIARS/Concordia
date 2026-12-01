// @vitest-environment jsdom
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { api } from "../../../api.js";
import { AutoLoopSection } from "./AutoLoopSection.js";

vi.mock("../../../api.js", () => ({ api: { autoLoopProjects: vi.fn(), setAutoLoopProject: vi.fn() } }));

describe("AutoLoopSection", () => {
  it("sets the selected project and reflects the persisted state", async () => {
    vi.mocked(api.autoLoopProjects).mockResolvedValue({ projects: [
      { code: "Cc", project: "Concordia", enabled: false },
      { code: "Ai", project: "Amicii", enabled: false },
    ] });
    vi.mocked(api.setAutoLoopProject).mockResolvedValue({ code: "Cc", enabled: true });
    render(<AutoLoopSection />);
    const concordia = await screen.findByRole<HTMLInputElement>("checkbox", { name: "[Cc] Concordia" });
    fireEvent.click(concordia);
    await waitFor(() => expect(concordia.checked).toBe(true));
    expect(api.setAutoLoopProject).toHaveBeenCalledWith("Cc", true);
    expect(screen.getByRole<HTMLInputElement>("checkbox", { name: "[Ai] Amicii" }).checked).toBe(false);
  });
});
