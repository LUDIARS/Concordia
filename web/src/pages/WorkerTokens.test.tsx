// @vitest-environment jsdom
import { afterEach, describe, expect, it, vi } from "vitest";
import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { WorkerTokens, type WorkerRow } from "./WorkerTokens.js";

// ワーカーのトークンの画面 (spec/feature/worker-gate.md 第 3 章)。 口の側の守りは native/tests/e2e/session_run_loop.mjs で見る。

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

const row: WorkerRow = {
  service: "concordia_worker_office", sites: ["head-office"], issuedBy: "user-1", issuedAt: "2026-12-30T00:00:00.000Z", expiresAt: "2027-03-30T00:00:00.000Z",
  lastUsedAt: null, previousUntil: null, connected: false,
};

function fake(answers: Record<string, unknown> = {}) {
  const sent: Array<[string, unknown]> = [];
  const call = vi.fn(async (path: string, body?: unknown) => {
    sent.push([path, body]);
    const answer = answers[path];
    if (answer instanceof Error) throw answer;
    return answer ?? { workers: [row] };
  });
  return { sent, call: call as unknown as Parameters<typeof WorkerTokens>[0]["call"] };
}

describe("WorkerTokens", () => {
  it("トークンを出すと、 その場で 1 度だけ見せ、 隠せる", async () => {
    const { sent, call } = fake();
    render(<WorkerTokens call={async <T,>(path: string, body?: unknown) => (path === "" && body ? { worker: "concordia_worker_vm", token: "ccw_secret" } as T : call!<T>(path, body))} />);
    await screen.findByText("concordia_worker_office");
    fireEvent.change(screen.getByLabelText("ワーカーの名前"), { target: { value: "concordia_worker_vm" } });
    fireEvent.change(screen.getByLabelText(/^任せる拠点/), { target: { value: "a, b" } });
    fireEvent.click(screen.getByRole("button", { name: "トークンを出す" }));
    const shown = await screen.findByRole("region", { name: "出したトークン" });
    expect(within(shown).getByText("ccw_secret")).toBeTruthy();
    fireEvent.click(within(shown).getByRole("button", { name: "隠す" }));
    expect(screen.queryByText("ccw_secret")).toBeNull();
    expect(sent.every(([path]) => path === "")).toBe(true);
  });

  it("取り消しは、 確かめてから送る", async () => {
    const { sent, call } = fake();
    render(<WorkerTokens call={call} />);
    const card = await screen.findByRole("article", { name: "concordia_worker_office" });
    const confirm = vi.spyOn(window, "confirm").mockReturnValue(false);
    fireEvent.click(within(card).getByRole("button", { name: "取り消す" }));
    await vi.waitFor(() => expect(confirm).toHaveBeenCalledTimes(1));
    expect(sent.map(([path]) => path)).toEqual([""]);
    confirm.mockReturnValue(true);
    await vi.waitFor(() => expect((within(card).getByRole("button", { name: "取り消す" }) as HTMLButtonElement).disabled).toBe(false));
    fireEvent.click(within(card).getByRole("button", { name: "取り消す" }));
    await vi.waitFor(() => expect(sent.map(([path]) => path)).toEqual(["", "/concordia_worker_office/revoke", ""]));
  });

  it("ある人が出した物を、 確かめてからまとめて取り消す", async () => {
    const { sent, call } = fake({ "/revoke-issued-by": { workers: ["concordia_worker_office"] } });
    render(<WorkerTokens call={call} />);
    const card = await screen.findByRole("article", { name: "concordia_worker_office" });
    vi.spyOn(window, "confirm").mockReturnValue(true);
    await vi.waitFor(() => expect((within(card).getByRole("button", { name: /全部取り消す/ }) as HTMLButtonElement).disabled).toBe(false));
    fireEvent.click(within(card).getByRole("button", { name: /全部取り消す/ }));
    expect((await screen.findByRole("status")).textContent).toContain("1 台");
    expect(sent).toContainEqual(["/revoke-issued-by", { issuedBy: "user-1" }]);
  });

  it("端末からの頼みは、 合言葉で中身を見てから許す", async () => {
    const { sent, call } = fake({ "/requests/ABCD-2345": { action: "issue", worker: "concordia_worker_vm", sites: ["a"], days: 30 }, "/requests/ABCD-2345/approve": { state: "approved" } });
    render(<WorkerTokens call={call} />);
    fireEvent.change(screen.getByLabelText("端末に出た合言葉"), { target: { value: " abcd-2345 " } });
    await vi.waitFor(() => expect((screen.getByRole("button", { name: "中身を見る" }) as HTMLButtonElement).disabled).toBe(false));
    fireEvent.click(screen.getByRole("button", { name: "中身を見る" }));
    const asked = await screen.findByRole("region", { name: "端末からの頼み" });
    expect(asked.textContent).toContain("concordia_worker_vm のトークンを新しく出す / 拠点 a / 30 日");
    fireEvent.click(within(asked).getByRole("button", { name: "許す" }));
    expect((await screen.findByRole("status")).textContent).toContain("許しました");
    expect(sent.some(([path]) => path.endsWith("/approve"))).toBe(true);
  });

  it("断られた理由を、 そのまま見せる", async () => {
    const { call } = fake({ "": new Error("Cernere でログインした公開の画面から開いてください。") });
    render(<WorkerTokens call={call} />);
    expect((await screen.findByRole("alert")).textContent).toContain("Cernere でログイン");
  });
});
