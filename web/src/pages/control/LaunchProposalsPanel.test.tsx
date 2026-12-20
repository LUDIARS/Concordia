// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../lib/admin-token.js";
import { LaunchProposalsPanel } from "./LaunchProposalsPanel.js";
import type { LaunchProposalView } from "./controlApi.js";

afterEach(() => {
  vi.unstubAllGlobals();
  storeAdminToken(null);
});

const baseProposal: LaunchProposalView = {
  id: "lp_1",
  kind: "kaizen-fix",
  source_key: "kaizen-1",
  project: "Concordia",
  title: "日次カイゼン: タイムアウト設定の整理",
  body: "1行目の詳細\n2行目の具体的な変更方針 (全文表示を確認)",
  task_reference: "actio:42",
  preferred_target: "hq-pc",
  origin_ref: "kaizen-run-1",
  issuer: "kaizen",
  state: "pending",
  selected_stages: null,
  selected_commander: null,
  selected_target: null,
  run_note: null,
  ticket_id: null,
  launched_session_id: null,
  launch_error: null,
  dismiss_reason: null,
  created_at: 1_700_000_000_000,
  updated_at: 1_700_000_000_000,
  expires_at: 1_700_604_800_000,
};

async function mountPanel(
  handler: (url: string, init?: RequestInit) => Response | Promise<Response>,
  token = "admin-token-for-ui-test",
) {
  storeAdminToken(token);
  const fetcher = vi.fn(async (url: unknown, init?: RequestInit) => handler(String(url), init));
  vi.stubGlobal("fetch", fetcher);
  const container = document.createElement("div");
  document.body.append(container);
  const root = createRoot(container);
  const onChanged = vi.fn();
  await act(async () => {
    root.render(<LaunchProposalsPanel onChanged={onChanged} />);
  });
  await act(async () => {
    await new Promise((resolve) => setTimeout(resolve, 0));
  });
  return {
    container,
    fetcher,
    onChanged,
    cleanup: async () => {
      await act(async () => root.unmount());
      container.remove();
    },
  };
}

describe("実装カード (LaunchProposalsPanel)", () => {
  it("承認前に提案の全文と既定 3 工程 (ON)・司令塔を表示し、管理トークン付きで実行できる", async () => {
    const proposals: LaunchProposalView[] = [baseProposal];
    const view = await mountPanel((url, init) => {
      if (url === "/v1/launch-proposals" && (!init?.method || init.method === "GET")) {
        return Response.json({ proposals, limit: 50, offset: 0 });
      }
      if (url === "/v1/launch-proposals/lp_1/run" && init?.method === "POST") {
        proposals[0] = {
          ...baseProposal,
          state: "launched",
          selected_stages: ["implement", "refute"],
          selected_commander: "neon",
          selected_target: "hq-pc",
          run_note: "優先して確認",
          ticket_id: "ot_11111111",
        };
        return Response.json({ proposal: proposals[0], launched: true, replayed: false, launch_origin: "self" });
      }
      return new Response("{}", { status: 404 });
    });

    try {
      const text = view.container.textContent ?? "";
      expect(text).toContain("日次カイゼン: タイムアウト設定の整理");
      expect(text).toContain("1行目の詳細");
      expect(text).toContain("2行目の具体的な変更方針 (全文表示を確認)");

      // 既定で 3 工程とも ON
      const checkboxes = [...view.container.querySelectorAll<HTMLInputElement>('input[type="checkbox"]')];
      expect(checkboxes).toHaveLength(3);
      expect(checkboxes.every((box) => box.checked)).toBe(true);

      // 設計を外し、司令塔を Neon に変更し、追加の指示を入力して実行
      await act(async () => {
        checkboxes[0]!.click();
      });
      const select = view.container.querySelector<HTMLSelectElement>('select[aria-label="司令塔"]')!;
      await act(async () => {
        select.value = "neon";
        select.dispatchEvent(new Event("change", { bubbles: true }));
      });
      const noteInput = view.container.querySelector<HTMLTextAreaElement>('textarea[aria-label="追加の指示"]')!;
      await act(async () => {
        const setter = Object.getOwnPropertyDescriptor(HTMLTextAreaElement.prototype, "value")?.set;
        setter?.call(noteInput, "優先して確認");
        noteInput.dispatchEvent(new Event("input", { bubbles: true }));
        noteInput.dispatchEvent(new Event("change", { bubbles: true }));
      });

      const runButton = [...view.container.querySelectorAll("button")].find((b) => b.textContent === "実行")!;
      await act(async () => {
        runButton.click();
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      const runCall = view.fetcher.mock.calls.find(
        ([url, init]) => url === "/v1/launch-proposals/lp_1/run" && init?.method === "POST",
      );
      expect(runCall).toBeDefined();
      const headers = runCall![1]!.headers as Record<string, string>;
      expect(headers["x-concordia-admin-token"]).toBe("admin-token-for-ui-test");
      expect(JSON.parse(String(runCall![1]!.body))).toEqual({
        stages: ["implement", "refute"],
        commander: "neon",
        target: "hq-pc",
        note: "優先して確認",
      });
      expect(view.onChanged).toHaveBeenCalled();
    } finally {
      await view.cleanup();
    }
  });

  it("起動失敗 (launch_failed) のエラー理由をカードに表示し、黙って pending に戻さない", async () => {
    const failedProposal: LaunchProposalView = {
      ...baseProposal,
      id: "lp_failed",
      state: "launch_failed",
      launch_error: "wt.exe spawn failed: ENOENT",
      selected_stages: ["design", "implement"],
      selected_commander: "claude",
    };
    const view = await mountPanel(() =>
      Response.json({ proposals: [failedProposal], limit: 50, offset: 0 }),
    );

    try {
      const alert = view.container.querySelector('[role="alert"]');
      expect(alert?.textContent).toContain("起動失敗: wt.exe spawn failed: ENOENT");
      expect(view.container.textContent).toContain("再実行");
    } finally {
      await view.cleanup();
    }
  });

  it("工程を 0 個にした実行はフロント側でも拒否してリクエストを送らない", async () => {
    const view = await mountPanel(() =>
      Response.json({ proposals: [baseProposal], limit: 50, offset: 0 }),
    );

    try {
      const checkboxes = [...view.container.querySelectorAll<HTMLInputElement>('input[type="checkbox"]')];
      for (const box of checkboxes) {
        await act(async () => {
          box.click();
        });
      }
      const runButton = [...view.container.querySelectorAll("button")].find((b) => b.textContent === "実行")!;
      await act(async () => {
        runButton.click();
      });

      expect(view.container.querySelector('[role="alert"]')?.textContent).toContain("工程を 1 つ以上選んでください");
      expect(
        view.fetcher.mock.calls.some(([url]) => String(url).includes("/run")),
      ).toBe(false);
    } finally {
      await view.cleanup();
    }
  });

  it("管理トークン付きで見送り (dismiss) できる", async () => {
    const proposals: LaunchProposalView[] = [baseProposal];
    const view = await mountPanel((url, init) => {
      if (url === "/v1/launch-proposals" && (!init?.method || init.method === "GET")) {
        return Response.json({ proposals, limit: 50, offset: 0 });
      }
      if (url === "/v1/launch-proposals/lp_1/dismiss" && init?.method === "POST") {
        proposals[0] = { ...baseProposal, state: "dismissed", dismiss_reason: "不要" };
        return Response.json({ proposal: proposals[0] });
      }
      return new Response("{}", { status: 404 });
    });

    try {
      const reasonInput = view.container.querySelector<HTMLInputElement>('input[aria-label="見送り理由"]')!;
      await act(async () => {
        const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")?.set;
        setter?.call(reasonInput, "不要");
        reasonInput.dispatchEvent(new Event("input", { bubbles: true }));
        reasonInput.dispatchEvent(new Event("change", { bubbles: true }));
      });
      const dismissButton = [...view.container.querySelectorAll("button")].find((b) => b.textContent === "見送る")!;
      await act(async () => {
        dismissButton.click();
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      const dismissCall = view.fetcher.mock.calls.find(
        ([url, init]) => url === "/v1/launch-proposals/lp_1/dismiss" && init?.method === "POST",
      );
      expect(dismissCall).toBeDefined();
      expect((dismissCall![1]!.headers as Record<string, string>)["x-concordia-admin-token"]).toBe(
        "admin-token-for-ui-test",
      );
      expect(JSON.parse(String(dismissCall![1]!.body))).toEqual({ reason: "不要" });
    } finally {
      await view.cleanup();
    }
  });

  it("実行先選択に接続中・持ち主一致の拠点だけを選べる表示にし、使えない拠点は disabled にし、拠点転送と site_pending を表示する", async () => {
    const targets = [
      { target: "hq-pc" as const, kind: "hq-pc" as const, label: "本社 PC (hq-pc)", site_id: null, selectable: true, reason: null },
      { target: "site:site-a" as const, kind: "site" as const, label: "拠点A (site-a)", site_id: "site-a", selectable: true, reason: null },
      { target: "site:site-off" as const, kind: "site" as const, label: "拠点Off (site-off)", site_id: "site-off", selectable: false, reason: "site_disconnected" },
      { target: "site:site-other" as const, kind: "site" as const, label: "拠点Other (site-other)", site_id: "site-other", selectable: false, reason: "owner_mismatch" },
    ];
    const proposals: LaunchProposalView[] = [
      baseProposal,
      {
        ...baseProposal,
        id: "lp_waiting",
        title: "別拠点で承認待ちの提案",
        state: "site_pending",
        selected_target: "site:site-a",
        target_site_id: "site-a",
      },
      {
        ...baseProposal,
        id: "lp_from_hq",
        title: "本社から届いた提案",
        state: "pending",
        hq_proposal_id: "lp_hq_99",
      },
    ];

    const view = await mountPanel((url, init) => {
      if (url === "/v1/launch-proposals" && (!init?.method || init.method === "GET")) {
        return Response.json({ proposals, targets, limit: 50, offset: 0 });
      }
      if (url === "/v1/launch-proposals/lp_1/run" && init?.method === "POST") {
        proposals[0] = {
          ...baseProposal,
          state: "site_pending",
          selected_stages: ["design", "implement", "refute"],
          selected_commander: "claude",
          selected_target: "site:site-a",
          target_site_id: "site-a",
        };
        return Response.json({
          proposal: proposals[0],
          launched: false,
          forwarded: true,
          target_site_id: "site-a",
          replayed: false,
        });
      }
      return new Response("{}", { status: 404 });
    });

    try {
      // 拠点で承認待ちセクションが表示されている
      const pendingSection = view.container.querySelector('[aria-label="拠点で承認待ち"]');
      expect(pendingSection?.textContent).toContain("拠点で承認待ち");
      expect(pendingSection?.textContent).toContain("別拠点で承認待ちの提案");
      expect(pendingSection?.textContent).toContain("site-a");

      // 本社から転送されたカードにはバッジが付く
      const fromHqCard = view.container.querySelector('[data-proposal-id="lp_from_hq"]');
      expect(fromHqCard?.textContent).toContain("本社から転送");

      // 実行先セレクト: hq-pc と site-a のみ選択可、未接続・持ち主不一致は disabled
      const firstCard = view.container.querySelector('[data-proposal-id="lp_1"]')!;
      const targetSelect = firstCard.querySelector<HTMLSelectElement>('select[aria-label="実行先"]')!;
      const options = [...targetSelect.options];
      expect(options.map((o) => [o.value, o.disabled])).toEqual([
        ["hq-pc", false],
        ["site:site-a", false],
        ["site:site-off", true],
        ["site:site-other", true],
      ]);
      expect(options[2]!.textContent).toContain("未接続");
      expect(options[3]!.textContent).toContain("持ち主不一致");

      // site:site-a を選ぶとボタンが「拠点へ転送」に変わり、target: "site:site-a" で送信される
      await act(async () => {
        targetSelect.value = "site:site-a";
        targetSelect.dispatchEvent(new Event("change", { bubbles: true }));
      });
      const forwardButton = [...firstCard.querySelectorAll("button")].find((b) => b.textContent === "拠点へ転送")!;
      expect(forwardButton).toBeDefined();
      await act(async () => {
        forwardButton.click();
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      const runCall = view.fetcher.mock.calls.find(
        ([url, init]) => url === "/v1/launch-proposals/lp_1/run" && init?.method === "POST",
      );
      expect(runCall).toBeDefined();
      expect(JSON.parse(String(runCall![1]!.body))).toEqual({
        stages: ["design", "implement", "refute"],
        commander: "claude",
        target: "site:site-a",
      });
    } finally {
      await view.cleanup();
    }
  });
});
