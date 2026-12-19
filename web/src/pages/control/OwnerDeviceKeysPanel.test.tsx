// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../lib/admin-token.js";
import { OwnerDeviceKeysPanel } from "./OwnerDeviceKeysPanel.js";
import type { OwnerDeviceKeyView } from "./controlApi.js";

afterEach(() => {
  vi.unstubAllGlobals();
  storeAdminToken(null);
});

function runtimeSecret(): string {
  const bytes = new Uint8Array(24);
  globalThis.crypto.getRandomValues(bytes);
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

async function mountPanel(
  handler: (url: string, init?: RequestInit) => Response | Promise<Response>,
  token = runtimeSecret(),
) {
  storeAdminToken(token);
  const fetcher = vi.fn(async (url: unknown, init?: RequestInit) => handler(String(url), init));
  vi.stubGlobal("fetch", fetcher);
  const container = document.createElement("div");
  document.body.append(container);
  const root = createRoot(container);
  await act(async () => {
    root.render(<OwnerDeviceKeysPanel />);
  });
  await act(async () => {
    await new Promise((resolve) => setTimeout(resolve, 0));
  });
  return {
    container,
    fetcher,
    token,
    cleanup: async () => {
      await act(async () => root.unmount());
      container.remove();
    },
  };
}

describe("ウィジェット端末の鍵管理パネル (OwnerDeviceKeysPanel)", () => {
  it("管理トークン付きで端末の鍵を発行し、平文を 1 回だけ表示し、失効できる", async () => {
    const keys: OwnerDeviceKeyView[] = [];
    const generatedPlain = runtimeSecret();
    const view = await mountPanel((url, init) => {
      if (url === "/v1/owner-device-keys" && (!init?.method || init.method === "GET")) {
        return Response.json({ keys: [...keys] });
      }
      if (url === "/v1/owner-device-keys" && init?.method === "POST") {
        const body = JSON.parse(String(init.body)) as { name: string };
        const created: OwnerDeviceKeyView = {
          id: "odk_1",
          name: body.name,
          issued_at: 1_700_000_000_000,
          revoked_at: null,
          last_used_at: null,
        };
        keys.push(created);
        return Response.json({ key: created, device_key: generatedPlain }, { status: 201 });
      }
      if (url === "/v1/owner-device-keys/odk_1/revoke" && init?.method === "POST") {
        keys[0] = { ...keys[0]!, revoked_at: 1_700_000_100_000 };
        return Response.json({ key: keys[0] });
      }
      return new Response("{}", { status: 404 });
    });

    try {
      expect(view.container.textContent).toContain("発行済みの端末の鍵はありません");

      // 端末名を入力して発行
      const input = view.container.querySelector<HTMLInputElement>('input[aria-label="端末の名前"]')!;
      await act(async () => {
        const setter = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")?.set;
        setter?.call(input, "iPhone 16 Pro");
        input.dispatchEvent(new Event("input", { bubbles: true }));
        input.dispatchEvent(new Event("change", { bubbles: true }));
      });

      const form = view.container.querySelector("form")!;
      await act(async () => {
        form.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true }));
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      // 平文が 1 回だけ表示され、管理トークンが送られている
      expect(view.container.querySelector('[data-testid="issued-device-key"]')?.textContent).toBe(generatedPlain);
      const issueCall = view.fetcher.mock.calls.find(
        ([url, init]) => url === "/v1/owner-device-keys" && init?.method === "POST",
      );
      expect((issueCall![1]!.headers as Record<string, string>)["x-concordia-admin-token"]).toBe(view.token);

      // 閉じると平文表示が消える
      const closeBtn = [...view.container.querySelectorAll("button")].find((b) => b.textContent === "控えたので閉じる")!;
      await act(async () => {
        closeBtn.click();
      });
      expect(view.container.querySelector('[data-testid="issued-device-key"]')).toBeNull();
      expect(view.container.textContent).not.toContain(generatedPlain);

      // 失効ボタンを押すと revoke API が呼ばれる
      const revokeBtn = [...view.container.querySelectorAll("button")].find((b) => b.textContent === "失効する")!;
      await act(async () => {
        revokeBtn.click();
      });
      await act(async () => {
        await new Promise((resolve) => setTimeout(resolve, 0));
      });

      const revokeCall = view.fetcher.mock.calls.find(
        ([url, init]) => url === "/v1/owner-device-keys/odk_1/revoke" && init?.method === "POST",
      );
      expect(revokeCall).toBeDefined();
      expect((revokeCall![1]!.headers as Record<string, string>)["x-concordia-admin-token"]).toBe(view.token);
      expect(view.container.textContent).toContain("失効済み");
    } finally {
      await view.cleanup();
    }
  });
});
