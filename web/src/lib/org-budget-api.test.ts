// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "./admin-token.js";
import { orgBudgetApi, OrgBudgetApiError } from "./org-budget-api.js";

// 組織キー予算の管理の口のクライアント (spec/feature/org-key-budget.md §7.1)。 読み出しにも管理トークンを付ける。
afterEach(() => {
  vi.unstubAllGlobals();
  storeAdminToken(null);
});

function stubFetch(respond: (url: string, init: RequestInit) => Response): { url: string; init: RequestInit }[] {
  const calls: { url: string; init: RequestInit }[] = [];
  vi.stubGlobal("fetch", vi.fn(async (input: unknown, init?: RequestInit) => {
    calls.push({ url: String(input), init: init ?? {} });
    return respond(String(input), init ?? {});
  }));
  return calls;
}

describe("組織キー予算のクライアント", () => {
  it("読み出しにも管理トークンを付け、絞り込みとページを問い合わせに載せる", async () => {
    storeAdminToken("secret");
    const calls = stubFetch(() => new Response(JSON.stringify({ people: [], total: 0, limit: 50, offset: 50 })));
    await orgBudgetApi.people({ companyId: "sub-a", limit: 50, offset: 50 });
    expect(calls[0].url).toBe("/v1/admin/budgets/people?company_id=sub-a&limit=50&offset=50");
    expect((calls[0].init.headers as Record<string, string>)["x-concordia-admin-token"]).toBe("secret");
    expect(calls[0].init.method).toBe("GET");
  });

  it("保存の 400 は問題の一覧を持つ OrgBudgetApiError にする", async () => {
    storeAdminToken("secret");
    stubFetch(() => new Response(JSON.stringify({ error: "invalid_config", issues: [{ code: "company_month_missing", companyId: "sub-a" }] }), { status: 400 }));
    const error = await orgBudgetApi.putCompany("sub-a", {
      day: { usd: null, turns: null }, month: { usd: null, turns: null }, session: null, verified_person: null, newcomer_person: null,
      max_sessions: null, max_sessions_per_person: null, max_new_requesters_per_day: null, reason: "",
    }).catch((e: unknown) => e);
    expect(error).toBeInstanceOf(OrgBudgetApiError);
    expect((error as OrgBudgetApiError).status).toBe(400);
    expect((error as OrgBudgetApiError).issues).toEqual([{ code: "company_month_missing", companyId: "sub-a" }]);
  });

  it("鍵の版の切り替えを本文で送る", async () => {
    storeAdminToken("secret");
    const calls = stubFetch(() => new Response(JSON.stringify({ ok: true })));
    await orgBudgetApi.setHmacKeyState({ version: 2, state: "leaked", reason: "漏えい" });
    expect(calls[0].url).toBe("/v1/admin/budgets/hmac-keys");
    expect(calls[0].init.method).toBe("POST");
    expect(JSON.parse(String(calls[0].init.body))).toEqual({ version: 2, state: "leaked", reason: "漏えい" });
  });

  it("ID で人の行を探すときは、 ID を URL に載せず本文で送る (§7.2・D7)", async () => {
    storeAdminToken("secret");
    const calls = stubFetch(() => new Response(JSON.stringify({ ok: true, people: [], missing_versions: [] })));
    const result = await orgBudgetApi.lookupPeople({ platform: "discord", requester_id: "123456789012345678" });
    expect(result).toEqual({ ok: true, people: [], missing_versions: [] });
    expect(calls[0].url).toBe("/v1/admin/budgets/people/lookup");
    expect(calls[0].init.method).toBe("POST");
    expect(JSON.parse(String(calls[0].init.body))).toEqual({ platform: "discord", requester_id: "123456789012345678" });
    expect((calls[0].init.headers as Record<string, string>)["x-concordia-admin-token"]).toBe("secret");
  });
});
