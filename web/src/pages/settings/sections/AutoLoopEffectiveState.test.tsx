// @vitest-environment jsdom
/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §12 (D9)
 * オートループの画面が、 保存値と別に実効値 (OFF) と止まっている理由を出すことを確かめる。
 */
import { cleanup, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it } from "vitest";
import { AutoLoopEffectiveState } from "./AutoLoopEffectiveState.js";

afterEach(cleanup);

describe("AutoLoopEffectiveState", () => {
  it("shows OFF with every reason while the patrol is stopped", () => {
    render(<AutoLoopEffectiveState effective={{ running: false, reasons: [
      { code: "separate_account_route_missing", text: "経路がまだ無い" },
      { code: "org_budget_stopped", text: "停止スイッチが入っています" },
    ] }} />);
    expect(screen.getByTestId("auto-loop-effective").textContent).toBe("OFF");
    expect(screen.getByText("経路がまだ無い")).toBeDefined();
    expect(screen.getByText("停止スイッチが入っています")).toBeDefined();
    expect(screen.getByText(/ON にしても巡回しません/)).toBeDefined();
  });

  it("shows ON without reasons while the patrol runs", () => {
    render(<AutoLoopEffectiveState effective={{ running: true, reasons: [] }} />);
    expect(screen.getByTestId("auto-loop-effective").textContent).toBe("ON (巡回中)");
    expect(screen.queryByText(/ON にしても巡回しません/)).toBeNull();
  });

  it("says the state is unknown when the server did not send it", () => {
    render(<AutoLoopEffectiveState effective={undefined} />);
    expect(screen.getByRole("status").textContent).toContain("取得できませんでした");
  });
});
