// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, renderHook, waitFor } from "@testing-library/react";
import { useLoopsPage } from "./use-loops-page.js";

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
});

const answer = (status: number, type: string) => vi.fn(async () => new Response("{}", { status, headers: { "content-type": type } }));

describe("useLoopsPage", () => {
  it("口が答えたときだけ、画面があるとみなす", async () => {
    vi.stubGlobal("fetch", answer(200, "application/json"));
    const { result } = renderHook(() => useLoopsPage());
    await waitFor(() => expect(result.current).toBe(true));
  });

  it.each([[404, "application/json"], [503, "application/json"], [200, "text/html"]])("%i %s なら載せない", async (status, type) => {
    const fetching = answer(status, type);
    vi.stubGlobal("fetch", fetching);
    const { result } = renderHook(() => useLoopsPage());
    await waitFor(() => expect(fetching).toHaveBeenCalled());
    await Promise.resolve();
    expect(result.current).toBe(false);
  });
});
