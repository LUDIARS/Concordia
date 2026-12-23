// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, render, screen } from "@testing-library/react";
import { MachinesSection } from "./PerformanceSections.js";

const apiMocks = vi.hoisted(() => ({ machinesList: vi.fn() }));
vi.mock("../../api.js", () => ({ api: apiMocks, fmtTs: (ts: number) => `ts:${ts}`, statusBadge: () => "" }));
vi.mock("../../hooks/useWsEvent.js", async () => {
  const { useEffect, useState } = await import("react");
  return {
    useLiveQuery: (fetcher: () => Promise<unknown>) => {
      const [data, setData] = useState<unknown>(null);
      useEffect(() => { void fetcher().then(setData); }, []);
      return { data };
    },
  };
});

afterEach(() => cleanup());

describe("MachinesSection", () => {
  it("報告の無い機械は不明と見せ、動いている数を書かない", async () => {
    apiMocks.machinesList.mockResolvedValue({
      machines: [{ host: "site-a", active: null, lost: null, ended: null, abandoned: null, last_seen_at: null, state: "unknown" }],
    });
    render(<MachinesSection />);
    expect((await screen.findByText("不明")).textContent).toBe("不明");
    expect(screen.queryByText(/active/)).toBeNull();
    expect(screen.queryByText(/ended/)).toBeNull();
    expect(screen.queryByText(/ts:/)).toBeNull();
  });

  it("TS 版の応答は今までどおり見せる", async () => {
    apiMocks.machinesList.mockResolvedValue({ machines: [{ host: "pc-1", active: 0, lost: 2, ended: 3, abandoned: 0, last_seen_at: 5 }] });
    render(<MachinesSection />);
    expect(await screen.findByText("active 0")).toBeTruthy();
    expect(screen.getByText("lost 2")).toBeTruthy();
    expect(screen.getByText("ts:5")).toBeTruthy();
    expect(screen.queryByText("不明")).toBeNull();
  });
});
