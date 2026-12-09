/**
 * 組織の停止スイッチ (spec/feature/org-key-budget.md §7.3)。 止めると組織キーのすべての呼び出しを次の予約から断る。
 * 止める・戻すの前に確認を挟む。
 */
import { useEffect, useState } from "react";
import type { OkbStop, OrgBudgetClient } from "../../lib/org-budget-api.js";
import { fmtTime } from "../../lib/org-budget-format.js";
import { dangerButton, ErrorBox, Notice, Panel, primaryButton, ReasonField } from "./parts.js";

export function StopSwitchPanel({ client }: { client: OrgBudgetClient }) {
  const [stop, setStop] = useState<OkbStop | null>(null);
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const load = async () => {
    try {
      setStop(await client.stop());
    } catch (e) {
      setError(e);
    }
  };
  useEffect(() => { void load(); }, [client]);

  const toggle = async () => {
    if (!stop) return;
    const next = !stop.stopped;
    const question = next
      ? "組織キーのすべての呼び出しを止めます。進行中の呼び出しも次の予約から断られます。止めますか?"
      : "停止スイッチを戻し、組織キーの呼び出しを再開します。よろしいですか?";
    if (!window.confirm(question)) return;
    setBusy(true);
    try {
      await client.putStop({ stopped: next, reason: reason.trim() });
      setReason("");
      setError(null);
      setNotice(next ? "止めました" : "再開しました");
      await load();
    } catch (e) {
      setError(e);
      setNotice(null);
    } finally {
      setBusy(false);
    }
  };

  return (
    <Panel
      title="停止スイッチ"
      description="組織キー (組織名義の API キー) のすべての呼び出しを止めます。会社 1 つを止めるときは、その会社の上限を 0 にします。"
    >
      {stop && (
        <div className="flex flex-wrap items-end gap-3">
          <div className="space-y-0.5">
            <div className={`text-sm font-semibold ${stop.stopped ? "text-danger" : "text-ok"}`} data-testid="stop-state">
              {stop.stopped ? "停止中" : "動作中"}
            </div>
            <div className="text-[11px] text-subtle">
              {stop.reason ? `理由: ${stop.reason} / ` : ""}最終更新 {fmtTime(stop.updated_at)}
            </div>
          </div>
          <ReasonField value={reason} onChange={setReason} />
          <button type="button" className={stop.stopped ? primaryButton : dangerButton} disabled={busy} onClick={() => void toggle()}>
            {stop.stopped ? "再開する" : "すべて止める"}
          </button>
        </div>
      )}
      <Notice text={notice} />
      <ErrorBox error={error} />
    </Panel>
  );
}
