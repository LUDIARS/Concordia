// @vitest-environment jsdom
/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 5・§12 (D8)
 * 予算の画面の会社の行が、 組織キーのセッションの数を同時セッション上限と並べて出すことを確かめる。
 */
import { cleanup, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it } from "vitest";
import { CompanySessions } from "./CompanySessions.js";

afterEach(cleanup);

describe("CompanySessions", () => {
  it("shows the running org-key sessions against the cap and marks a reached company", () => {
    render(<CompanySessions sessions={{ active: 2, max: 2, max_per_person: 1, reached: true }} />);
    const box = screen.getByTestId("company-sessions");
    expect(box.textContent).toContain("2 / 2");
    expect(box.textContent).toContain("人ごと 1");
    expect(screen.getByRole("status").textContent).toBe("上限");
  });

  it("says there is no cap when the company has none", () => {
    render(<CompanySessions sessions={{ active: 0, max: null, max_per_person: 2, reached: false }} />);
    expect(screen.getByTestId("company-sessions").textContent).toContain("上限なし");
    expect(screen.queryByRole("status")).toBeNull();
  });

  it("renders nothing when the server did not send the counts", () => {
    const { container } = render(<CompanySessions sessions={undefined} />);
    expect(container.textContent).toBe("");
  });
});
