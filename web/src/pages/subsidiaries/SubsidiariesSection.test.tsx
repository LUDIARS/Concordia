// @vitest-environment jsdom
/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 5・§12 (D8)
 * 同時セッション上限は組織キー予算の会社の段へ移した。 子会社の設定フォームは上限を持たず、 送らず、 置き場を案内する。
 */
import { act } from "react";
import { createRoot } from "react-dom/client";
import { afterEach, describe, expect, it, vi } from "vitest";
import { SubsidiariesSection } from "./SubsidiariesSection.js";

afterEach(() => { vi.unstubAllGlobals(); });

describe("SubsidiariesSection session cap (moved to the organization key budget)", () => {
  it("has no session cap field, does not send one, and points to the budget page", async () => {
    const posts: unknown[] = [];
    vi.stubGlobal("fetch", vi.fn(async (url: unknown, options?: RequestInit) => {
      const path = String(url);
      if ((options?.method ?? "GET") === "POST" && path === "/v1/subsidiaries") {
        posts.push(JSON.parse(String(options?.body)));
        return new Response(JSON.stringify({ subsidiary: {} }));
      }
      if (path.startsWith("/v1/delegation/templates")) return new Response(JSON.stringify({ templates: [] }));
      return new Response(JSON.stringify({ subsidiaries: [] }));
    }));
    const container = document.createElement("div");
    document.body.append(container);
    const root = createRoot(container);
    try {
      await act(async () => { root.render(<SubsidiariesSection />); });
      expect([...container.querySelectorAll("label")].some((l) => l.textContent?.includes("同時セッション上限"))).toBe(false);
      expect(container.querySelector("[data-testid=subsidiary-session-cap-moved]")?.textContent).toContain("組織キー予算");
      const create = [...container.querySelectorAll("button")].find((b) => b.textContent === "作成")!;
      await act(async () => { create.click(); });
      expect(posts).toHaveLength(1);
      expect(posts[0]).not.toHaveProperty("max_sessions");
    } finally {
      act(() => root.unmount());
      container.remove();
    }
  });
});
