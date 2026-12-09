/**
 * 依頼者の HMAC の鍵の版 (spec/feature/org-key-budget.md §10.2)。 鍵の値は出さない。
 *
 * 状態の移り方は backend `KEY_TRANSITIONS` と同じ: 有効 → 引退中・廃止・漏えい、 引退中 → 有効・廃止・漏えい、 漏えい → 廃止。
 * 漏えい・廃止へ切り替える前は確認を挟む。 廃止する版にひも付けが残っていれば、 もう 1 度確かめてから force で送る
 * (ひも付けを失った人は新しい依頼者として数える)。
 */
import { useEffect, useState } from "react";
import { OrgBudgetApiError, type OkbKey, type OkbKeys, type OkbKeyState, type OrgBudgetClient } from "../../lib/org-budget-api.js";
import { dangerButton, ErrorBox, Notice, Panel, ReasonField, secondaryButton } from "./parts.js";

const STATE_LABEL: Record<OkbKeyState, string> = { active: "有効", retiring: "引退中", retired: "廃止", leaked: "漏えい" };
const NEXT_STATES: Record<OkbKeyState, readonly OkbKeyState[]> = {
  active: ["retiring", "leaked", "retired"],
  retiring: ["active", "leaked", "retired"],
  leaked: ["retired"],
  retired: [],
};
const ACTION_LABEL: Record<OkbKeyState, string> = { active: "有効にする", retiring: "引退させる", leaked: "漏えいの印を付ける", retired: "廃止する" };
const DANGEROUS: ReadonlySet<OkbKeyState> = new Set(["leaked", "retired"]);

/** その版で選べる次の状態 (未登録の版は、 読み込まれていれば「有効」で足せる)。 */
export function nextStatesOf(key: OkbKey): readonly OkbKeyState[] {
  if (key.state === null) return key.loaded ? ["active"] : [];
  return NEXT_STATES[key.state];
}

function confirmText(key: OkbKey, state: OkbKeyState): string {
  if (state === "leaked") {
    return `鍵 v${key.version} に「漏えい」の印を付けます。この版では書き込まなくなり、元には戻せません (次は廃止だけ)。`
      + "先に新しい版を足してください。続けますか?";
  }
  if (state === "retired") {
    return `鍵 v${key.version} を廃止します。この版では照合しなくなり、元には戻せません。`
      + (key.link_count > 0 ? `この版のひも付けが ${key.link_count} 件残っています。` : "") + "続けますか?";
  }
  return `鍵 v${key.version} を「${STATE_LABEL[state]}」にします。続けますか?`;
}

export function HmacKeysPanel({ client }: { client: OrgBudgetClient }) {
  const [keys, setKeys] = useState<OkbKeys | null>(null);
  const [reason, setReason] = useState("");
  const [error, setError] = useState<unknown>(null);
  const [notice, setNotice] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);

  const load = async () => {
    try {
      setKeys(await client.hmacKeys());
    } catch (e) {
      setError(e);
    }
  };
  useEffect(() => { void load(); }, [client]);

  const change = async (key: OkbKey, state: OkbKeyState) => {
    if (!window.confirm(confirmText(key, state))) return;
    setBusy(true);
    try {
      try {
        await client.setHmacKeyState({ version: key.version, state, reason: reason.trim() });
      } catch (e) {
        if (!(e instanceof OrgBudgetApiError && e.code === "key_version_in_use")) throw e;
        const forced = window.confirm(
          `鍵 v${key.version} のひも付けがまだ残っています。廃止すると、その人たちは新しい依頼者として数えられます。それでも廃止しますか?`,
        );
        if (!forced) {
          setNotice(null);
          return;
        }
        await client.setHmacKeyState({ version: key.version, state, reason: reason.trim(), force: true });
      }
      setError(null);
      setNotice(`鍵 v${key.version} を「${STATE_LABEL[state]}」にしました`);
      setReason("");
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
      title="HMAC の鍵の版"
      description="依頼者の ID は管制ごとの鍵の HMAC で持ちます。鍵の値は Cc の外の秘密の置き場にあり、ここには出ません。新しい版は env で読み込ませてから「有効にする」で足します。"
    >
      {keys && (
        <div className="space-y-2">
          <div className="text-xs">
            書き込みに使う版: <span className="font-semibold">{keys.write_version === null ? "なし (書き込めません)" : `v${keys.write_version}`}</span>
          </div>
          {keys.missing_versions.length > 0 && (
            <div role="alert" className="rounded border border-danger/50 bg-danger/10 px-3 py-2 text-xs text-danger">
              読み込まれていない版があります: {keys.missing_versions.map((v) => `v${v}`).join("、")}。この版のひも付けは照合できません。
            </div>
          )}
          <table className="w-full text-xs">
            <thead className="text-subtle text-left">
              <tr><th className="pr-3 py-1 font-normal">版</th><th className="pr-3 py-1 font-normal">状態</th><th className="pr-3 py-1 font-normal">読み込み</th><th className="pr-3 py-1 font-normal text-right">ひも付け</th><th className="py-1 font-normal">操作</th></tr>
            </thead>
            <tbody>
              {keys.keys.map((key) => (
                <tr key={key.version} className="border-t border-border" data-testid={`hmac-key-${key.version}`}>
                  <td className="pr-3 py-1">v{key.version}</td>
                  <td className={`pr-3 py-1 ${key.state === "leaked" ? "text-danger font-semibold" : ""}`}>{key.state ? STATE_LABEL[key.state] : "未登録"}</td>
                  <td className="pr-3 py-1">{key.loaded ? "あり" : <span className="text-danger">なし</span>}</td>
                  <td className="pr-3 py-1 text-right">{key.link_count}</td>
                  <td className="py-1">
                    <div className="flex flex-wrap gap-1">
                      {nextStatesOf(key).map((state) => (
                        <button key={state} type="button" disabled={busy} className={DANGEROUS.has(state) ? dangerButton : secondaryButton}
                          onClick={() => void change(key, state)}>
                          {ACTION_LABEL[state]}
                        </button>
                      ))}
                    </div>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
          {keys.keys.length === 0 && <div className="text-xs text-subtle">鍵の版はまだありません。</div>}
          <ReasonField value={reason} onChange={setReason} />
        </div>
      )}
      <Notice text={notice} />
      <ErrorBox error={error} />
    </Panel>
  );
}
