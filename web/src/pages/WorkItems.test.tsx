// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { MemoryRouter } from "react-router-dom";
import { afterEach, describe, expect, it, vi } from "vitest";
import { fakeServer, json } from "../test-server.js";
import { WorkItems } from "./WorkItems.js";

afterEach(() => { cleanup(); vi.unstubAllGlobals(); });
const show = () => render(<MemoryRouter><WorkItems /></MemoryRouter>);

describe("作業の一覧", () => {
  it("自分だけでは題と会話へのリンク、組織全体では件数と状態だけを見せる", async () => {
    const user = userEvent.setup();
    fakeServer({
      "GET /v1/nexus/work?scope=mine": () => json({ scope: "mine", items: [
        { siteId: "site-a", workId: "w1", runId: "run-1", projectKey: "Concordia", title: "テストを足す", state: "waiting", startedAt: null, updatedAt: "2026-12-24T00:00:00Z" },
        { siteId: "site-a", workId: "w2", runId: "run-2", projectKey: null, title: "済んだ物", state: "done", startedAt: null, updatedAt: "2026-12-24T00:00:00Z" },
      ] }),
      "GET /v1/nexus/work?scope=org": () => json({ scope: "org", details: true, projects: [
        { projectKey: "Concordia", total: 3, states: { active: 2, waiting: 1 }, items: [{ siteName: "だれかの PC", title: "ひみつの題" }] },
      ] }),
    });
    show();
    expect(await screen.findByText("テストを足す")).toBeInTheDocument();
    expect(screen.getAllByRole("link", { name: "会話" }).map((link) => link.getAttribute("href"))).toEqual(["/chat/session/site-a/run-1"]);
    await user.click(screen.getByRole("button", { name: "組織全体" }));
    const row = within(await screen.findByRole("table")).getByRole("row", { name: /Concordia/ });
    expect(within(row).getAllByRole("cell").map((cell) => cell.textContent)).toEqual(["3", "2", "1", "0", "0", "0", "0"]);
    expect(document.body.textContent).not.toContain("ひみつの題");
    expect(document.body.textContent).not.toContain("だれかの PC");
    expect(screen.queryByText("テストを足す")).toBeNull();
  });

  it("使えない理由と、空のときの訳を出す", async () => {
    fakeServer({ "GET /v1/nexus/work": () => json({ error: "nexus_work_unavailable" }, 503) });
    show();
    expect(await screen.findByText("この Cc では、作業の一覧を使えません。")).toBeInTheDocument();
    cleanup();
    fakeServer({ "GET /v1/nexus/work": () => json({ scope: "mine", items: [] }) });
    show();
    expect(await screen.findByText(/自分の作業はありません/)).toBeInTheDocument();
  });
});
