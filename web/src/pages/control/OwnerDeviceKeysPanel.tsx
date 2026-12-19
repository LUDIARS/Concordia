/**
 * Web `/control` の端末の鍵管理欄 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * - 本人の iPhone ウィジェットからの書き込み (POST) に使う端末の鍵を発行・一覧表示・失効する。
 * - 管理トークン (`sendWithAdminToken`) が必須。
 * - 平文の鍵は発行直後に 1 回だけ表示し、閉じたら二度と参照できない (サーバ側も SHA-256 ハッシュのみ保持)。
 */
import { useState } from "react";
import { ReconnectingStatus } from "../../components/ReconnectingStatus.js";
import {
  ApiError,
  controlApi,
  type OwnerDeviceKeyList,
  type OwnerDeviceKeyView,
} from "./controlApi.js";
import { usePolling } from "./usePolling.js";

function formatTimestamp(ms: number | null): string {
  if (!ms) return "未使用";
  return new Intl.DateTimeFormat("ja-JP", { dateStyle: "short", timeStyle: "short" }).format(ms);
}

export function OwnerDeviceKeysPanel() {
  const [manualData, setManualData] = useState<OwnerDeviceKeyList | null>(null);
  const [manualError, setManualError] = useState<string | null>(null);
  const [deviceName, setDeviceName] = useState("");
  const [busy, setBusy] = useState(false);
  const [actionError, setActionError] = useState<string | null>(null);
  const [issuedSecret, setIssuedSecret] = useState<{ name: string; key: string } | null>(null);

  const polling = usePolling((signal) => controlApi.ownerDeviceKeys(signal), 30_000);
  const data = polling.data ?? manualData;
  const effectiveError = polling.error ?? manualError;

  const isAuthPromptNeeded = effectiveError !== null
    && (effectiveError.includes("admin_token_required") || effectiveError.includes("admin_token_mismatch"));

  const handleUnlock = async () => {
    setManualError(null);
    try {
      const next = await controlApi.ownerDeviceKeys(undefined, { promptToken: true });
      setManualData(next);
      polling.reload();
    } catch (err) {
      setManualError(err instanceof ApiError ? err.message : String(err));
    }
  };

  const handleIssue = async (event: React.FormEvent) => {
    event.preventDefault();
    setActionError(null);
    const trimmed = deviceName.trim();
    if (!trimmed) {
      setActionError("端末の名前を入力してください。");
      return;
    }
    setBusy(true);
    try {
      const issued = await controlApi.issueOwnerDeviceKey(trimmed);
      setIssuedSecret({ name: issued.key.name, key: issued.device_key });
      setDeviceName("");
      const next = await controlApi.ownerDeviceKeys(undefined);
      setManualData(next);
      polling.reload();
    } catch (err) {
      setActionError(err instanceof Error ? err.message : String(err));
    } finally {
      setBusy(false);
    }
  };

  const handleRevoke = async (item: OwnerDeviceKeyView) => {
    setActionError(null);
    setBusy(true);
    try {
      await controlApi.revokeOwnerDeviceKey(item.id);
      const next = await controlApi.ownerDeviceKeys(undefined);
      setManualData(next);
      polling.reload();
    } catch (err) {
      setActionError(err instanceof Error ? err.message : String(err));
    } finally {
      setBusy(false);
    }
  };

  const keys = data?.keys ?? [];
  const activeCount = keys.filter((k) => k.revoked_at === null).length;

  return (
    <section className="space-y-3 border border-border rounded p-4" aria-label="ウィジェット端末の鍵">
      <div className="flex items-baseline justify-between gap-3">
        <h2 className="text-lg font-semibold">
          ウィジェット端末の鍵 {data ? `(有効 ${activeCount} 本)` : ""}
        </h2>
        <span className="text-xs text-subtle">iPhone ウィジェットの書き込み (POST) 認証用</span>
      </div>

      {polling.reconnecting ? (
        <ReconnectingStatus />
      ) : isAuthPromptNeeded ? (
        <div className="flex flex-wrap items-center gap-3 rounded border border-border p-3 text-sm">
          <span>端末の鍵の確認・発行・失効には管理トークンが必要です。</span>
          <button
            type="button"
            onClick={() => { void handleUnlock(); }}
            className="border border-border rounded px-3 py-1 hover:bg-surface"
          >
            管理トークンを入力して読み込む
          </button>
        </div>
      ) : effectiveError && !effectiveError.includes("HTTP 404") ? (
        <p role="alert" className="text-amber-400 text-sm">
          端末の鍵を取得できません: {effectiveError}
        </p>
      ) : null}

      {issuedSecret && (
        <div
          role="status"
          className="rounded border border-amber-500/50 bg-amber-500/10 p-3 space-y-2 text-sm"
        >
          <div className="font-medium">
            「{issuedSecret.name}」の端末の鍵を発行しました (この表示は今回限りです)
          </div>
          <p className="text-xs text-subtle">
            iPhone スクリプトの Authorization: Bearer に設定してください。閉じると二度と表示されません。
          </p>
          <code
            data-testid="issued-device-key"
            className="block rounded bg-surface border border-border px-2 py-1.5 font-mono text-xs break-all select-all"
          >
            {issuedSecret.key}
          </code>
          <button
            type="button"
            onClick={() => setIssuedSecret(null)}
            className="border border-border rounded px-3 py-1 text-xs hover:bg-surface"
          >
            控えたので閉じる
          </button>
        </div>
      )}

      <form onSubmit={(e) => { void handleIssue(e); }} className="flex flex-wrap gap-2 items-end text-sm">
        <label className="flex-1 min-w-[200px] flex flex-col gap-1">
          <span className="text-xs text-subtle">新しい端末の名前</span>
          <input
            aria-label="端末の名前"
            value={deviceName}
            disabled={busy}
            onChange={(e) => setDeviceName(e.target.value)}
            placeholder="例: iPhone 16 Pro"
            className="bg-surface border border-border rounded px-2 py-1.5 text-sm"
          />
        </label>
        <button
          type="submit"
          disabled={busy}
          className="bg-accent text-white rounded px-4 py-1.5 text-sm font-medium disabled:opacity-50"
        >
          端末の鍵を発行
        </button>
      </form>

      {actionError && (
        <p role="alert" className="text-sm text-red-400">
          {actionError}
        </p>
      )}

      {data && keys.length === 0 && (
        <p className="text-subtle text-sm">
          発行済みの端末の鍵はありません (0 本のあいだウィジェットからの書き込みは全て拒否されます)。
        </p>
      )}

      {keys.length > 0 && (
        <ul className="space-y-2">
          {keys.map((item) => {
            const revoked = item.revoked_at !== null;
            return (
              <li
                key={item.id}
                data-device-key-id={item.id}
                className="flex flex-wrap items-center justify-between gap-2 border border-border rounded px-3 py-2 text-sm"
              >
                <div className="space-y-0.5">
                  <div className="flex items-center gap-2">
                    <span className="font-medium">{item.name}</span>
                    <span className="text-xs rounded border border-border px-1.5 py-0.5">
                      {revoked ? "失効済み" : "有効"}
                    </span>
                    <span className="text-xs text-subtle font-mono">{item.id}</span>
                  </div>
                  <div className="text-xs text-subtle flex flex-wrap gap-3">
                    <span>発行: {formatTimestamp(item.issued_at)}</span>
                    <span>最終利用: {formatTimestamp(item.last_used_at)}</span>
                    {revoked && <span>失効: {formatTimestamp(item.revoked_at)}</span>}
                  </div>
                </div>
                {!revoked && (
                  <button
                    type="button"
                    disabled={busy}
                    onClick={() => { void handleRevoke(item); }}
                    className="border border-red-500/40 text-red-400 rounded px-3 py-1 text-xs hover:bg-red-500/10 disabled:opacity-50"
                  >
                    失効する
                  </button>
                )}
              </li>
            );
          })}
        </ul>
      )}
    </section>
  );
}
