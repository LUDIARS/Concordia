// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { act, cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { OrgBudgetApiError, type OkbCompany, type OkbPerson, type OkbUsage, type OrgBudgetClient } from "../lib/org-budget-api.js";
import { LegacyBudgetNotice } from "../components/LegacyBudgetNotice.js";
import { OrgBudget } from "./OrgBudget.js";

// 組織キー予算の管理の画面 (spec/feature/org-key-budget.md §7.1・§7.2 D7・§10.2、 タスク B7)。
// vi.mock はモジュール共有で他ファイルに負けるので、 クライアントを偽物で渡す。

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

const zero = { usd: 0, turns: 0 };
const usage = (dayUsd: number, monthUsd: number): OkbUsage => ({
  day: { settled: { usd: dayUsd, turns: 1 }, reserved: zero },
  month: { settled: { usd: monthUsd, turns: 1 }, reserved: zero },
});

const companies: OkbCompany[] = [
  { company_id: "head-office", name: "本社", head_office: true, required_missing: false, config: null, usage: usage(0, 0) },
  { company_id: "sub-glab", name: "GLAB", head_office: false, required_missing: true, config: null, usage: usage(0, 0) },
];

const person = (overrides: Partial<OkbPerson> = {}): OkbPerson => ({
  id: "okbp_1", company_id: "sub-glab", display_name: "alice", verified: false, link_count: 2, created_at: 1, last_used_at: 2,
  override: null,
  limits: { day: { usd: 1, turns: 10 }, month: { usd: 5, turns: 50 }, session: { usd: 3, turns: 30 } },
  usage: usage(0.4, 0.6),
  ...overrides,
});

function fakeClient(overrides: Partial<OrgBudgetClient> = {}): OrgBudgetClient {
  const ok = async () => ({ ok: true as const });
  return {
    orgs: vi.fn(async () => ({ orgs: [{ vendor: "anthropic" as const, config: null, usage: usage(0, 0), reserve_ok: true }] })),
    putOrg: vi.fn(ok),
    companies: vi.fn(async () => ({ companies })),
    putCompany: vi.fn(ok),
    self: vi.fn(async () => ({ config: null, usage: usage(0, 0) })),
    putSelf: vi.fn(ok),
    people: vi.fn(async () => ({ people: [person()], total: 1, limit: 50, offset: 0 })),
    putPersonLimits: vi.fn(ok),
    personLinks: vi.fn(async () => ({ links: [] })),
    lookupPeople: vi.fn(async () => ({ ok: true as const, people: [], missing_versions: [] })),
    splitLink: vi.fn(async () => ({ ok: true as const, person_id: "okbp_2" })),
    merge: vi.fn(ok),
    ledger: vi.fn(async () => ({ entries: [], total: 0, limit: 50, offset: 0 })),
    refusals: vi.fn(async () => ({ refusals: [], total: 0, limit: 50, offset: 0 })),
    adminLog: vi.fn(async () => ({ entries: [], total: 0, limit: 50, offset: 0 })),
    stop: vi.fn(async () => ({ stopped: false, reason: "", updated_at: null })),
    putStop: vi.fn(ok),
    hmacKeys: vi.fn(async () => ({ keys: [{ version: 1, state: "active" as const, loaded: true, link_count: 3 }], write_version: 1, missing_versions: [] })),
    setHmacKeyState: vi.fn(ok),
    ...overrides,
  };
}

async function openTab(label: string): Promise<void> {
  await act(async () => { fireEvent.click(screen.getByRole("tab", { name: label })); });
}

describe("組織キー予算の画面", () => {
  it("上限が欠けている会社を示す", async () => {
    render(<OrgBudget client={fakeClient()} />);
    const alert = await screen.findByTestId("required-missing");
    expect(alert.textContent).toContain("GLAB");
    expect(within(await screen.findByTestId("company-sub-glab")).getByText("上限が欠けています")).toBeTruthy();
    expect(within(screen.getByTestId("company-head-office")).queryByText("上限が欠けています")).toBeNull();
  });

  it("会社の保存で 400 が返ったら問題の一覧を出す", async () => {
    const putCompany = vi.fn(async () => {
      throw new OrgBudgetApiError(400, "invalid_config", [
        { code: "company_month_missing", companyId: "sub-glab" },
        { code: "company_exceeds_org", companyId: "sub-glab", vendor: "anthropic", period: "day" },
      ]);
    });
    render(<OrgBudget client={fakeClient({ putCompany })} />);
    const row = await screen.findByTestId("company-sub-glab");
    fireEvent.change(within(row).getByLabelText("会社の日 USD"), { target: { value: "10" } });
    await act(async () => { fireEvent.click(within(row).getByRole("button", { name: "保存" })); });
    expect(putCompany).toHaveBeenCalledWith("sub-glab", expect.objectContaining({ day: { usd: 10, turns: null }, month: { usd: null, turns: null } }));
    const alert = within(row).getByRole("alert");
    expect(alert.textContent).toContain("GLAB の会社の段に月の USD の上限が要ります");
    expect(alert.textContent).toContain("GLAB の日の上限が、Anthropic の組織の段の日の上限を超えます");
  });

  it("読めない値は送らずに知らせる", async () => {
    const putOrg = vi.fn(async () => ({ ok: true as const }));
    render(<OrgBudget client={fakeClient({ putOrg })} />);
    const form = await screen.findByTestId("org-anthropic");
    fireEvent.change(within(form).getByLabelText("Anthropic の月 USD"), { target: { value: "-3" } });
    await act(async () => { fireEvent.click(within(form).getByRole("button", { name: "保存" })); });
    expect(putOrg).not.toHaveBeenCalled();
    expect(within(form).getByRole("alert").textContent).toContain("月の USD");
  });

  it("人の一覧で新しい依頼者を示し、確認を挟んで確認済みへ上げる。使用は割合で、本人へ伝える文を添える", async () => {
    const putPersonLimits = vi.fn(async () => ({ ok: true as const }));
    const confirm = vi.spyOn(window, "confirm").mockReturnValue(true);
    render(<OrgBudget client={fakeClient({ putPersonLimits })} />);
    await openTab("人");
    const card = await screen.findByTestId("person-okbp_1");
    expect(within(card).getByText("新しい依頼者")).toBeTruthy();
    expect(within(card).getByTestId("usage-今日").textContent).toBe("40%");
    expect(within(card).getByTestId("usage-今月").textContent).toBe("12%");
    expect(within(card).getByTestId("remaining-message").textContent).toBe("今日は上限の 40% を使っています、今月は上限の 12% を使っています。");
    await act(async () => { fireEvent.click(within(card).getByRole("button", { name: "確認済みにする" })); });
    expect(confirm).toHaveBeenCalled();
    expect(putPersonLimits).toHaveBeenCalledWith("okbp_1", expect.objectContaining({ verified: true }));
  });

  it("上書きを全部空欄で保存すると上書きを外す", async () => {
    const putPersonLimits = vi.fn(async () => ({ ok: true as const }));
    const client = fakeClient({
      putPersonLimits,
      people: vi.fn(async () => ({ people: [person({ verified: true, override: { day: { usd: 2, turns: null }, month: null, session: null } })], total: 1, limit: 50, offset: 0 })),
    });
    render(<OrgBudget client={client} />);
    await openTab("人");
    const card = await screen.findByTestId("person-okbp_1");
    expect(within(card).getByText("確認済み")).toBeTruthy();
    fireEvent.click(within(card).getByRole("button", { name: "上書き・表示名" }));
    fireEvent.change(within(card).getByLabelText("上書きの日 USD"), { target: { value: "" } });
    await act(async () => { fireEvent.click(within(card).getByRole("button", { name: "上書きを保存" })); });
    expect(putPersonLimits).toHaveBeenCalledWith("okbp_1", expect.objectContaining({ override: null, display_name: "alice" }));
  });

  it("同じ会社の行だけをまとめる先に選べ、確認を挟んでまとめる", async () => {
    const merge = vi.fn(async () => ({ ok: true as const }));
    vi.spyOn(window, "confirm").mockReturnValue(true);
    const client = fakeClient({
      merge,
      people: vi.fn(async () => ({
        people: [person(), person({ id: "okbp_2", display_name: "alice (slack)" }), person({ id: "okbp_3", company_id: "head-office", display_name: "bob" })],
        total: 3, limit: 50, offset: 0,
      })),
    });
    render(<OrgBudget client={client} />);
    await openTab("人");
    await screen.findByTestId("person-okbp_3");
    fireEvent.change(screen.getByLabelText("まとめる元"), { target: { value: "okbp_2" } });
    const into = screen.getByLabelText("まとめる先") as HTMLSelectElement;
    expect([...into.options].map((option) => option.value)).toEqual(["", "okbp_1"]);
    fireEvent.change(into, { target: { value: "okbp_1" } });
    await act(async () => { fireEvent.click(screen.getByRole("button", { name: "まとめる" })); });
    expect(merge).toHaveBeenCalledWith({ from: "okbp_2", into: "okbp_1", reason: "" });
  });

  it("ひも付けを新しい行へ分ける (最後の 1 つは分けられない)", async () => {
    const splitLink = vi.fn(async () => ({ ok: true as const, person_id: "okbp_9" }));
    vi.spyOn(window, "confirm").mockReturnValue(true);
    const client = fakeClient({
      splitLink,
      personLinks: vi.fn(async () => ({ links: [
        { id: "l1", platform: "discord" as const, key_version: 1, created_at: 1 },
        { id: "l2", platform: "slack" as const, key_version: 1, created_at: 2 },
      ] })),
    });
    render(<OrgBudget client={client} />);
    await openTab("人");
    const card = await screen.findByTestId("person-okbp_1");
    await act(async () => { fireEvent.click(within(card).getByRole("button", { name: "ひも付け" })); });
    const buttons = await within(card).findAllByRole("button", { name: "新しい行へ分ける" });
    await act(async () => { fireEvent.click(buttons[1]); });
    expect(splitLink).toHaveBeenCalledWith("okbp_1", "l2", expect.any(String));
  });

  it("停止スイッチは確認を挟み、断れば送らない", async () => {
    const putStop = vi.fn(async () => ({ ok: true as const }));
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValueOnce(true);
    render(<OrgBudget client={fakeClient({ putStop })} />);
    expect((await screen.findByTestId("stop-state")).textContent).toBe("動作中");
    await act(async () => { fireEvent.click(screen.getByRole("button", { name: "すべて止める" })); });
    expect(putStop).not.toHaveBeenCalled();
    await act(async () => { fireEvent.click(screen.getByRole("button", { name: "すべて止める" })); });
    expect(confirm).toHaveBeenCalledTimes(2);
    expect(putStop).toHaveBeenCalledWith({ stopped: true, reason: "" });
  });

  it("鍵を漏えい・廃止へ切り替える前に確認を挟み、ひも付けが残る廃止はもう 1 度確かめて force で送る", async () => {
    const setHmacKeyState = vi.fn(async (body: { force?: boolean }) => {
      if (!body.force) throw new OrgBudgetApiError(409, "key_version_in_use");
      return { ok: true as const };
    });
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValue(true);
    render(<OrgBudget client={fakeClient({ setHmacKeyState })} />);
    await openTab("HMAC の鍵");
    const row = await screen.findByTestId("hmac-key-1");
    expect(within(row).getByText("有効")).toBeTruthy();
    await act(async () => { fireEvent.click(within(row).getByRole("button", { name: "漏えいの印を付ける" })); });
    expect(setHmacKeyState).not.toHaveBeenCalled();
    await act(async () => { fireEvent.click(within(row).getByRole("button", { name: "廃止する" })); });
    expect(confirm).toHaveBeenCalledTimes(3);
    expect(setHmacKeyState).toHaveBeenNthCalledWith(1, { version: 1, state: "retired", reason: "" });
    expect(setHmacKeyState).toHaveBeenNthCalledWith(2, { version: 1, state: "retired", reason: "", force: true });
  });

  it("記録のタブで台帳・止めた記録・管理の記録を見る", async () => {
    const client = fakeClient({
      ledger: vi.fn(async () => ({ entries: [{
        id: "led_1", at: 1, session_id: null, launch_kind: "consult", vendor: "anthropic", model: "m", company_tier: "company:sub-glab",
        subject_tier: "person:okbp_1", input_tokens: 1000, output_tokens: 200, cache_read_tokens: 0, cache_write_tokens: 0,
        web_search_requests: 0, web_fetch_requests: 0, usd: 0.25, turns: 1, estimated: false, price_version: "v",
      }], total: 1, limit: 50, offset: 0 })),
      refusals: vi.fn(async () => ({ refusals: [{ id: 1, reason: "person_month_exhausted", stage: "reserve", tier_key: null, company_id: "sub-glab", session_id: null, count: 2, first_at: 1, last_at: 2 }], total: 1, limit: 50, offset: 0 })),
      adminLog: vi.fn(async () => ({ entries: [{ id: 1, at: 1, action: "stop.put", target: "org", before: null, after: { stopped: true }, reason: "点検" }], total: 1, limit: 50, offset: 0 })),
    });
    render(<OrgBudget client={client} />);
    await openTab("記録");
    expect(await screen.findByText("person:okbp_1")).toBeTruthy();
    await act(async () => { fireEvent.click(screen.getByRole("tab", { name: "止めた記録" })); });
    expect(await screen.findByText("person_month_exhausted")).toBeTruthy();
    await act(async () => { fireEvent.click(screen.getByRole("tab", { name: "管理の記録" })); });
    expect(await screen.findByText("点検")).toBeTruthy();
  });
});

describe("旧の予算の画面の知らせ", () => {
  it("置き換える予定であることを示す", () => {
    render(<LegacyBudgetNotice name="個人の AI 予算" />);
    expect(screen.getByTestId("legacy-budget-notice").textContent).toContain("個人の AI 予算は組織キー予算に置き換える予定です。");
  });
});
