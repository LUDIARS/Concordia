/**
 * クライアントの鍵 (CLI と MCP が管理トークンの代わりに使う)。発行と失効。
 * 平文は発行の答えにだけ出る。この部品の中にだけ持ち、閉じれば消える (どこにも残さない)。
 *
 * @implements spec/feature/cc-web-screens.md — クライアントの鍵
 */
import { useCallback, useEffect, useRef, useState } from "react";
import { ccRequest, explainError, isDeliveryUncertain, needsAdminToken } from "../../../lib/cc-request.js";

const PATH = "/v1/admin/interface-clients";
const ERRORS: Record<string, string> = {
  interfaces_disabled: "クライアントの鍵は、この Cc では切ってあります (CONCORDIA_INTERFACES)。",
  interfaces_unavailable: "この Cc では、クライアントの鍵を使えません。",
  not_found: "この鍵は、もう失効しています。",
};
const ALL = "*";
/** グループの名前は権限の文字そのもの (`cards:read`) なので、隣に日本語を添える。 */
const GROUP_LABEL: Record<string, string> = {
  [ALL]: "全部", cards: "カード", work: "作業", sessions: "セッション", machines: "機械", tasks: "台帳", desk: "依頼窓口", proposals: "起動の提案",
  prs: "PR", testing: "動作確認の宣言", confirms: "確認待ち", issues: "Issue", projects: "プロジェクト", services: "サービス", teams: "チーム",
  sprints: "スプリント", taskflow: "タスク", usage: "使用量", hooks: "フックの記録", goals: "デイリーゴール", cases: "案件", jobs: "定時ジョブ",
  knowledge: "ナレッジ", dictionary: "辞書", changes: "辞書の提案", rules: "ルール", settings: "設定", budget: "予算", clients: "鍵",
};

interface InterfaceClient {
  id: string; name: string; grants: string[]; owner_user_id: string | null; created_at: number; last_used_at: number | null; revoked_at: number | null;
}
interface ClientList { clients: InterfaceClient[]; groups: string[]; enabled: boolean }

const time = (ms: number | null) => ms === null ? "まだ使っていない" : new Date(ms).toLocaleString("ja-JP");

export function InterfaceClientsSection() {
  const [list, setList] = useState<ClientList | null>(null);
  const [locked, setLocked] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [issued, setIssued] = useState<{ name: string; token: string } | null>(null);
  const [busy, setBusy] = useState(false);
  const lock = useRef(false);

  const load = useCallback(async (admin: "saved" | "ask") => {
    try {
      setList(await ccRequest<ClientList>(PATH, { admin }));
      setLocked(false);
      setError(null);
    } catch (cause) {
      setLocked(needsAdminToken(cause));
      setError(explainError(cause, ERRORS));
    }
  }, []);
  useEffect(() => { void load("saved"); }, [load]);

  const change = async (action: () => Promise<void>, uncertain: string): Promise<boolean> => {
    if (lock.current) return false;
    lock.current = true;
    setBusy(true);
    try {
      await action();
      await load("saved");
      return true;
    } catch (cause) {
      const message = isDeliveryUncertain(cause) ? uncertain : explainError(cause, ERRORS);
      await load("saved");
      setError(message);
      return false;
    } finally {
      lock.current = false;
      setBusy(false);
    }
  };
  const issue = (name: string, grants: string[], owner: string) => change(async () => {
    const answer = await ccRequest<{ client: InterfaceClient; token: string }>(PATH, {
      method: "POST", admin: "ask", body: { name, grants, ...(owner ? { owner_user_id: owner } : {}) },
    });
    setIssued({ name: answer.client.name, token: answer.token });
  }, "鍵を作れたか分かりません。知らない鍵が一覧に増えていたら、失効させてください。");
  const revoke = (client: InterfaceClient) => {
    if (!window.confirm(`「${client.name}」の鍵を失効させますか？ この鍵を使う CLI や AI は、すぐ使えなくなります。`)) return;
    void change(async () => { await ccRequest(`${PATH}/${encodeURIComponent(client.id)}/revoke`, { method: "POST", admin: "ask", body: {} }); },
      "失効できたか分かりません。一覧を確かめてください。");
  };

  return (
    <div className="space-y-4">
      <div>
        <h2 className="text-lg font-semibold">クライアントの鍵</h2>
        <p className="mt-1 text-sm text-subtle">CLI (concordia-cli) と MCP (concordia-mcp) が使う鍵です。AI には管理トークンを渡さず、要る分だけを選んだこの鍵を渡します。人の承認が要る操作は、この鍵ではできません。</p>
      </div>
      {error && <p role="alert" className="text-sm text-warn">{error}</p>}
      {locked && <button type="button" onClick={() => void load("ask")} className="rounded border border-border px-3 py-1 text-sm hover:bg-muted">管理トークンを入れて読み込む</button>}
      {issued && (
        <div role="status" className="space-y-2 rounded border border-warn/50 bg-warn/10 p-3 text-sm">
          <p className="font-medium">「{issued.name}」の鍵を作りました。見られるのは今だけです。</p>
          <code className="block select-all break-all rounded border border-border bg-bg px-2 py-1 text-xs">{issued.token}</code>
          <p className="text-xs text-subtle">使う側の環境変数 CONCORDIA_CLIENT_TOKEN に入れてください。会話やファイルには貼らないでください。</p>
          <button type="button" onClick={() => setIssued(null)} className="rounded border border-border px-3 py-1 text-xs hover:bg-muted">控えたので閉じる</button>
        </div>
      )}
      {list && !list.enabled && <p role="status" className="text-sm text-warn">{ERRORS.interfaces_disabled}</p>}
      {list?.enabled && <IssueForm groups={list.groups} busy={busy} onIssue={issue} />}
      {list && <ClientsTable clients={list.clients} canRevoke={list.enabled && !busy} onRevoke={revoke} />}
    </div>
  );
}

function IssueForm({ groups, busy, onIssue }: { groups: string[]; busy: boolean; onIssue: (name: string, grants: string[], owner: string) => Promise<boolean> }) {
  const [name, setName] = useState("");
  const [owner, setOwner] = useState("");
  const [grants, setGrants] = useState<ReadonlySet<string>>(new Set());
  const toggle = (grant: string) => setGrants((current) => {
    const next = new Set(current);
    if (!next.delete(grant)) next.add(grant);
    return next;
  });
  return (
    <form className="space-y-3 rounded border border-border p-3 text-sm" onSubmit={(event) => {
      event.preventDefault();
      if (!name.trim() || grants.size === 0) return;
      void onIssue(name.trim(), [...grants], owner.trim()).then((done) => {
        if (!done) return;
        setName("");
        setOwner("");
        setGrants(new Set());
      });
    }}>
      <div className="flex flex-wrap gap-3">
        <label className="text-xs text-subtle">鍵の名前
          <input aria-label="鍵の名前" value={name} maxLength={60} disabled={busy} onChange={(event) => setName(event.target.value)} placeholder="例: 自分の PC の AI" className="mt-1 block rounded border border-border bg-bg px-2 py-1 text-sm text-text" />
        </label>
        <label className="text-xs text-subtle">持ち主の利用者 ID (任意。入れると、その人の分も読めます)
          <input aria-label="持ち主の利用者 ID" value={owner} maxLength={200} disabled={busy} onChange={(event) => setOwner(event.target.value)} className="mt-1 block rounded border border-border bg-bg px-2 py-1 text-sm text-text" />
        </label>
      </div>
      <fieldset disabled={busy}>
        <legend className="mb-1 text-xs text-subtle">できること (要る分だけ)</legend>
        <ul className="grid gap-x-4 gap-y-1 sm:grid-cols-2 lg:grid-cols-3">
          {[ALL, ...groups].map((group) => (
            <li key={group} className="flex items-center gap-2">
              <span className="min-w-0 flex-1 truncate">{GROUP_LABEL[group] ?? group} <code className="text-xs text-subtle">{group}</code></span>
              {([["read", "読む"], ["write", "書く"]] as const).map(([level, label]) => (
                <label key={level} className="flex items-center gap-1 text-xs">
                  <input type="checkbox" aria-label={`${group}:${level}`} checked={grants.has(`${group}:${level}`)} onChange={() => toggle(`${group}:${level}`)} />{label}
                </label>
              ))}
            </li>
          ))}
        </ul>
      </fieldset>
      <button type="submit" disabled={busy || !name.trim() || grants.size === 0} className="rounded bg-accent px-3 py-1 text-white disabled:opacity-50">鍵を作る</button>
    </form>
  );
}

function ClientsTable({ clients, canRevoke, onRevoke }: { clients: InterfaceClient[]; canRevoke: boolean; onRevoke: (client: InterfaceClient) => void }) {
  if (clients.length === 0) return <p className="text-sm text-subtle">作った鍵はありません。</p>;
  return (
    <ul aria-label="鍵の一覧" className="space-y-2">
      {clients.map((client) => (
        <li key={client.id} className={`flex flex-wrap items-center gap-2 rounded border border-border px-3 py-2 text-sm ${client.revoked_at === null ? "" : "opacity-60"}`}>
          <div className="min-w-0 flex-1">
            <div><strong>{client.name}</strong> <span className="text-xs text-subtle">{client.revoked_at === null ? "使える" : `失効 ${time(client.revoked_at)}`}</span></div>
            <div className="break-words font-mono text-xs text-subtle">{client.grants.join(" ")}</div>
            <div className="text-xs text-subtle">作った日 {time(client.created_at)} · 最後に使った日 {time(client.last_used_at)}{client.owner_user_id && ` · 持ち主 ${client.owner_user_id}`}</div>
          </div>
          {client.revoked_at === null && (
            <button type="button" disabled={!canRevoke} onClick={() => onRevoke(client)} className="rounded border border-danger/60 px-3 py-1 text-xs text-danger disabled:opacity-50">失効させる</button>
          )}
        </li>
      ))}
    </ul>
  );
}
