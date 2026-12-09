// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";

// 部署の編集画面 (spec/feature/departments.md §5・§9.8)。 月次予算の倍率は B10 で外した (org-key-budget.md §11.1)。
// API は vi.mock ではなく client で渡す (vitest のモジュール共有で、 他ファイルの api.js のモックに負けるため)。
const update = vi.fn(async (_id: string, body: unknown) => ({ department: { ...department, ...(body as object) } }));
const client = { departmentUpdate: update } as never;

const department = {
  id: "dept-qa", subsidiary_id: null, name: "技術相談課", slug: "qa", description: "",
  settings: {
    launch: { provider: "claude" }, projects: [],
    output: { thinking: "inherit", status_card: "inherit", session_info_card: "inherit", cost_report: "inherit" },
  },
  settings_error: null, rules_text: "", sort_order: 0, use_case_id: null, is_default: false,
  discord_forum_id: null, archived: false, archived_at: null,
};

const { DepartmentEditor } = await import("./DepartmentEditor.js");

afterEach(() => { cleanup(); vi.clearAllMocks(); });

describe("DepartmentEditor — 保存する設定", () => {
  it("画面に項目の無い設定 (初回だけの注入・自動確認) を保存で落とさない", async () => {
    const consult = { ...department, settings: { ...department.settings, startup_inject: "initial-only", auto_check: "off" } };
    render(<DepartmentEditor department={consult as never} useCases={[]} onSaved={() => {}} client={client} />);
    fireEvent.click(screen.getByText("保存"));
    await waitFor(() => expect(update).toHaveBeenCalled());
    expect(update.mock.calls[0]![1]).toMatchObject({ settings: { startup_inject: "initial-only", auto_check: "off" } });
  });

  it("月次予算の倍率の入力欄を持たず、 保存する設定に倍率を足さない (org-key-budget.md B10)", async () => {
    render(<DepartmentEditor department={department as never} useCases={[]} onSaved={() => {}} client={client} />);
    expect(screen.queryByLabelText("予算のコスト倍率")).toBeNull();
    fireEvent.click(screen.getByText("保存"));
    await waitFor(() => expect(update).toHaveBeenCalled());
    expect((update.mock.calls[0]![1] as { settings: Record<string, unknown> }).settings).not.toHaveProperty("budget");
  });
});

// 話し方 (departments.md §9.8)。 古い保存値に無ければ標準として出す。
describe("DepartmentEditor — 話し方", () => {
  it("標準から非エンジニア向けへ切り替えて保存する", async () => {
    render(<DepartmentEditor department={department as never} useCases={[]} onSaved={() => {}} client={client} />);
    const select = screen.getByLabelText("話し方") as HTMLSelectElement;
    expect(select.value).toBe("standard");
    fireEvent.change(select, { target: { value: "non-engineer" } });
    fireEvent.click(screen.getByText("保存"));
    await waitFor(() => expect(update).toHaveBeenCalled());
    expect(update.mock.calls[0]![1]).toMatchObject({ settings: { audience: "non-engineer" } });
  });
});
