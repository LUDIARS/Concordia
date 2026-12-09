// @vitest-environment jsdom
/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.2・§12 (D7)
 * 本人から残りを聞かれた持ち主が、 ID で行を探して「本人へ伝える文」(割合だけ) を見られることを確かめる。
 * クライアントは差し替えの値を渡し、 モジュールの差し替えには頼らない。
 */
import { cleanup, fireEvent, render, screen, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it } from "vitest";
import type { OkbPerson, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { OrgBudgetApiError } from "../../lib/org-budget-api.js";
import { PersonLookup } from "./PersonLookup.js";

afterEach(cleanup);

const RAW_ID = "123456789012345678";
const zero = { usd: 0, turns: 0 };

function person(overrides: Partial<OkbPerson> = {}): OkbPerson {
  return {
    id: "person-1", company_id: "sub1", display_name: "依頼者A", verified: true, link_count: 1, created_at: 1, last_used_at: 1, override: null,
    limits: { day: { usd: 5, turns: 50 }, month: { usd: 30, turns: 300 }, session: null },
    usage: { day: { settled: { usd: 2.5, turns: 3 }, reserved: zero }, month: { settled: { usd: 3, turns: 10 }, reserved: zero } },
    ...overrides,
  };
}

function fakeClient(lookup: (body: { platform: string; requester_id: string }) => Promise<{ ok: true; people: OkbPerson[]; missing_versions: number[] }>) {
  const calls: Array<{ platform: string; requester_id: string }> = [];
  const client = {
    lookupPeople: async (body: { platform: string; requester_id: string }) => {
      calls.push(body);
      return lookup(body);
    },
  } as unknown as OrgBudgetClient;
  return { client, calls };
}

function search(platform: "discord" | "slack", id: string) {
  fireEvent.change(screen.getByLabelText("プラットフォーム"), { target: { value: platform } });
  fireEvent.change(screen.getByLabelText("依頼者の ID"), { target: { value: id } });
  fireEvent.click(screen.getByRole("button", { name: "探す" }));
}

describe("PersonLookup", () => {
  it("ID で探し、 見つかった行と本人へ伝える文 (割合だけ) を出し、 入力欄を空にする", async () => {
    const { client, calls } = fakeClient(async () => ({ ok: true, people: [person()], missing_versions: [] }));
    render(<PersonLookup client={client} companyName={() => "子会社A"} onChanged={() => undefined} />);
    search("discord", ` ${RAW_ID} `);
    await waitFor(() => expect(screen.getByRole("status").textContent).toBe("この ID の行が 1 件見つかりました。"));
    expect(calls).toEqual([{ platform: "discord", requester_id: RAW_ID }]);
    expect(screen.getByTestId("person-person-1")).toBeTruthy();
    const message = screen.getByTestId("remaining-message").textContent ?? "";
    expect(message).toBe("今日は上限の 50% を使っています、今月は上限の 10% を使っています。");
    expect(message).not.toMatch(/USD/);
    expect((screen.getByLabelText("依頼者の ID") as HTMLInputElement).value).toBe("");
    expect(screen.getByTestId("person-lookup").textContent).not.toContain(RAW_ID);
  });

  it("見つからなければそう示し、 鍵の読み込まれていない版があれば言い切らない", async () => {
    const { client } = fakeClient(async () => ({ ok: true, people: [], missing_versions: [2] }));
    render(<PersonLookup client={client} companyName={() => "子会社A"} onChanged={() => undefined} />);
    search("slack", "U0ABCDEF123");
    await waitFor(() => expect(screen.getByRole("status").textContent).toContain("見つかりませんでした"));
    expect(screen.getByRole("status").textContent).toContain("v2");
    expect(screen.queryByTestId("remaining-message")).toBeNull();
  });

  it("断られたら理由を出し、 そのときも入力欄を空にする", async () => {
    const { client } = fakeClient(async () => { throw new OrgBudgetApiError(400, "invalid_requester_id"); });
    render(<PersonLookup client={client} companyName={() => "子会社A"} onChanged={() => undefined} />);
    search("discord", "abc");
    await waitFor(() => expect(screen.getByRole("alert").textContent).toContain("ID の形が正しくありません"));
    expect((screen.getByLabelText("依頼者の ID") as HTMLInputElement).value).toBe("");
  });

  it("ID が空なら探さない", () => {
    const { client, calls } = fakeClient(async () => ({ ok: true, people: [], missing_versions: [] }));
    render(<PersonLookup client={client} companyName={() => "子会社A"} onChanged={() => undefined} />);
    expect((screen.getByRole("button", { name: "探す" }) as HTMLButtonElement).disabled).toBe(true);
    fireEvent.submit(screen.getByRole("button", { name: "探す" }).closest("form") as HTMLFormElement);
    expect(calls).toEqual([]);
  });
});
