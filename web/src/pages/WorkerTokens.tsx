import { useCallback, useEffect, useState } from "react";

// ワーカー (各環境に置く Cc) が管制につなぐためのトークンを出す画面。
// 出す・入れ替える・取り消すは、 Cernere でログインした組織の管理者だけが行える (管理トークンでは通らない)。
// トークンの値は出したときの答えにしか入らないので、 この画面を離れると二度と見られない。
// 端末 (concordia-cli worker-token) から頼まれた分は、 端末に出た合言葉を打って許す。 値はその端末だけが受け取る。
// @implements spec/feature/worker-gate.md — 3. トークン

export interface WorkerRow {
  service: string;
  sites: string[];
  /** 考える仕事 (チームの投稿や記事が入る) も運んでよい */
  thinking?: boolean;
  /** Cc に置いた審査の頼みを、 その環境の Revisor に渡してよい */
  reviews?: boolean;
  /** オートループを任せた拠点。任せていなければ null */
  loopSite?: string | null;
  issuedBy: string;
  issuedAt: string;
  expiresAt: string;
  lastUsedAt: string | null;
  previousUntil: string | null;
  connected: boolean;
}
export interface TokenRequest {
  action: "issue" | "rotate" | "revoke";
  worker: string;
  sites?: string[];
  days?: number;
  thinking?: boolean;
  reviews?: boolean;
  loopSite?: string;
}

const PATH = "/v1/admin/worker-tokens";
const REASONS: Record<string, string> = {
  cernere_login_required: "Cernere でログインした公開の画面から開いてください。この場所からは出せません。",
  same_origin_only: "この画面から送り直してください。",
  human_only: "人の操作だけを受けます。",
  worker_gate_disabled: "この Cc は、公開の道のワーカーを受けない設定です。",
  already_issued: "このワーカーには、使えるトークンがもうあります。入れ替えるか、取り消してから出してください。",
  site_taken: "その拠点は、別のワーカーに任せてあります。",
  name_taken: "その名前は、別の道のワーカーが使っています。",
  invalid_name: "名前は concordia_worker_ で始め、小文字の英数字と下線で書いてください (50 文字まで)。",
  invalid_sites: "登録のある拠点を、1 つ以上書いてください。",
  invalid_days: "期限は 1 日から 365 日までです。",
  worker_not_found: "このワーカーに、使えるトークンはありません。",
  request_not_found: "その合言葉の頼みはありません。打ち間違いか、10 分が過ぎています。",
};
const ACTIONS: Record<TokenRequest["action"], string> = { issue: "新しく出す", rotate: "入れ替える", revoke: "取り消す" };

export async function callWorkerTokens<T>(path: string, body?: unknown): Promise<T> {
  const response = await fetch(PATH + path, body === undefined ? undefined : { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  const read = await response.json().catch(() => null) as (T & { error?: string }) | null;
  if (response.ok && read) return read;
  throw new Error(REASONS[read?.error ?? ""] ?? `できませんでした (${response.status}${read?.error ? ` ${read.error}` : ""})`);
}

const time = (iso: string | null): string => (iso ? new Date(iso).toLocaleString("ja-JP") : "まだ無い");
const field = "mt-1 w-full bg-surface border border-border rounded px-2 py-1";
const button = "px-3 py-1 rounded border border-accent text-accent disabled:opacity-40";

export function WorkerTokens({ call = callWorkerTokens }: { call?: typeof callWorkerTokens }) {
  const [workers, setWorkers] = useState<WorkerRow[] | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const [issued, setIssued] = useState<{ worker: string; token: string } | null>(null);
  const [form, setForm] = useState({ worker: "concordia_worker_", sites: "", days: "90", thinking: false, reviews: false, loopSite: "" });
  const [code, setCode] = useState("");
  const [asked, setAsked] = useState<{ code: string; ask: TokenRequest } | null>(null);
  const [said, setSaid] = useState<string | null>(null);

  const refresh = useCallback(async () => setWorkers((await call<{ workers: WorkerRow[] }>("")).workers), [call]);
  const run = useCallback(async (work: () => Promise<void>) => {
    setBusy(true);
    setError(null);
    setSaid(null);
    try {
      await work();
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  }, []);
  useEffect(() => { void run(refresh); }, [run, refresh]);

  const issue = () => run(async () => {
    const sites = form.sites.split(/[\s,、]+/).filter(Boolean);
    const made = await call<{ worker: string; token: string }>("", { worker: form.worker.trim(), sites, days: Number(form.days), ...(form.thinking ? { thinking: true } : {}), ...(form.reviews ? { reviews: true } : {}), ...(form.loopSite.trim() ? { loopSite: form.loopSite.trim() } : {}) });
    setIssued(made);
    await refresh();
  });
  const rotate = (worker: string) => run(async () => {
    setIssued(await call<{ worker: string; token: string }>(`/${encodeURIComponent(worker)}/rotate`, { days: Number(form.days) }));
    await refresh();
  });
  const revoke = (worker: string) => run(async () => {
    if (!window.confirm(`${worker} のトークンを取り消します。つながっていれば、すぐ切れます。`)) return;
    await call(`/${encodeURIComponent(worker)}/revoke`, {});
    setIssued((before) => (before?.worker === worker ? null : before));
    await refresh();
  });
  const revokeAllBy = (issuer: string) => run(async () => {
    const names = (workers ?? []).filter((row) => row.issuedBy === issuer).map((row) => row.service);
    if (!window.confirm(`${issuer} が出したトークンを全部取り消します (${names.join("、")})。つながっていれば、すぐ切れます。`)) return;
    const { workers: ended } = await call<{ workers: string[] }>("/revoke-issued-by", { issuedBy: issuer });
    setSaid(`${ended.length} 台のトークンを取り消しました。`);
    await refresh();
  });
  const look = () => run(async () => {
    const wanted = code.trim().toUpperCase();
    setAsked({ code: wanted, ask: await call<TokenRequest>(`/requests/${encodeURIComponent(wanted)}`) });
  });
  const decide = (approve: boolean) => run(async () => {
    if (!asked) return;
    const told = await call<{ state: string; error?: string }>(`/requests/${encodeURIComponent(asked.code)}/${approve ? "approve" : "decline"}`, {});
    setAsked(null);
    setCode("");
    if (told.state === "failed") throw new Error(REASONS[told.error ?? ""] ?? `できませんでした (${told.error})`);
    setSaid(approve ? "許しました。結果は、頼んだ端末に出ます。" : "断りました。何も変えていません。");
    await refresh();
  });

  return (
    <div className="space-y-6 max-w-4xl">
      <header className="space-y-1">
        <h1 className="text-lg font-semibold">ワーカー</h1>
        <p className="text-subtle text-sm">
          各環境に置く Cc が、この管制につなぐためのトークンです。1 台に 1 つ出し、その環境の秘密の置き場に入れます。
          Cernere でログインした組織の管理者だけが出せます。
        </p>
      </header>

      {error && <div role="alert" className="text-danger text-sm">{error}</div>}
      {said && <div role="status" className="text-sm">{said}</div>}

      {issued && (
        <section aria-label="出したトークン" className="border border-accent rounded p-3 space-y-2">
          <p className="text-sm">{issued.worker} のトークンです。もう一度は見られません。その環境の CONCORDIA_WORKER_TOKEN に、秘密として入れてください。</p>
          <code className="block break-all bg-surface rounded px-2 py-1 text-sm">{issued.token}</code>
          <div className="flex gap-2 text-sm">
            <button type="button" className={button} onClick={() => void navigator.clipboard?.writeText(issued.token)}>コピー</button>
            <button type="button" className={button} onClick={() => setIssued(null)}>隠す</button>
          </div>
        </section>
      )}

      <section className="space-y-2">
        <h2 className="font-semibold">出してあるトークン</h2>
        {workers?.length === 0 && <p className="text-subtle text-sm">まだありません。</p>}
        {workers?.map((row) => (
          <article key={row.service} aria-label={row.service} className="border border-border rounded p-3 text-sm space-y-1">
            <div className="flex flex-wrap items-center gap-2">
              <strong>{row.service}</strong>
              <span>{row.connected ? "つながっている" : "つながっていない"}</span>
              <span className="ml-auto flex gap-2">
                <button type="button" disabled={busy} className={button} onClick={() => void rotate(row.service)}>入れ替える</button>
                <button type="button" disabled={busy} className={button} onClick={() => void revoke(row.service)}>取り消す</button>
              </span>
            </div>
            <div className="text-subtle">
              拠点 {row.sites.join("、")} / 期限 {time(row.expiresAt)} / 最後に使った {time(row.lastUsedAt)} / 出した人 {row.issuedBy}
              {row.thinking && <> / 考える仕事も任せる</>}
              {row.reviews && <> / 審査の頼みも任せる</>}
              {row.loopSite && <> / オートループを任せる拠点: {row.loopSite}</>}
              {row.previousUntil && <> / 前のトークンは {time(row.previousUntil)} まで使える</>}
              {" "}<button type="button" disabled={busy} className="underline disabled:opacity-40" onClick={() => void revokeAllBy(row.issuedBy)}>この人が出した物を全部取り消す</button>
            </div>
          </article>
        ))}
      </section>

      <form className="space-y-2 text-sm" onSubmit={(event) => { event.preventDefault(); void issue(); }}>
        <h2 className="font-semibold text-base">新しく出す</h2>
        <label className="block">ワーカーの名前<input className={field} value={form.worker} onChange={(e) => setForm({ ...form, worker: e.target.value })} /></label>
        <label className="block">任せる拠点 (いくつもあればカンマで区切る)<input className={field} value={form.sites} onChange={(e) => setForm({ ...form, sites: e.target.value })} /></label>
        <label className="block">使える日数 (入れ替えるときも同じ)<input className={field} type="number" min={1} max={365} value={form.days} onChange={(e) => setForm({ ...form, days: e.target.value })} /></label>
        <label className="flex items-start gap-2"><input type="checkbox" className="mt-1" checked={form.thinking} onChange={(e) => setForm({ ...form, thinking: e.target.checked })} />考える仕事も任せる (チームの投稿や記事が、その環境の Nexus に渡ります)</label>
        <label className="flex items-start gap-2"><input type="checkbox" className="mt-1" checked={form.reviews} onChange={(e) => setForm({ ...form, reviews: e.target.checked })} />審査の頼みも任せる (Cc に置いた審査の頼みを、その環境の Revisor に渡します)</label>
        <label className="block">オートループを任せる拠点 (上の拠点の 1 つ。空なら任せない)<input className={field} value={form.loopSite} onChange={(e) => setForm({ ...form, loopSite: e.target.value })} /></label>
        <button type="submit" disabled={busy} className={button}>トークンを出す</button>
      </form>

      <form className="space-y-2 text-sm" onSubmit={(event) => { event.preventDefault(); void look(); }}>
        <h2 className="font-semibold text-base">端末からの頼みを許す</h2>
        <label className="block">端末に出た合言葉<input className={field} value={code} placeholder="ABCD-2345" onChange={(e) => { setCode(e.target.value); setAsked(null); }} /></label>
        <button type="submit" disabled={busy || code.trim() === ""} className={button}>中身を見る</button>
      </form>
      {asked && (
        <section aria-label="端末からの頼み" className="border border-border rounded p-3 text-sm space-y-2">
          <p>
            {asked.ask.worker} のトークンを{ACTIONS[asked.ask.action]}
            {asked.ask.sites && <> / 拠点 {asked.ask.sites.join("、")}</>}
            {asked.ask.days !== undefined && <> / {asked.ask.days} 日</>}
            {asked.ask.thinking && <> / 考える仕事も任せる</>}
            {asked.ask.reviews && <> / 審査の頼みも任せる</>}
            {asked.ask.loopSite && <> / オートループを任せる拠点: {asked.ask.loopSite}</>}
          </p>
          <div className="flex gap-2">
            <button type="button" disabled={busy} className={button} onClick={() => void decide(true)}>許す</button>
            <button type="button" disabled={busy} className={button} onClick={() => void decide(false)}>断る</button>
          </div>
        </section>
      )}
    </div>
  );
}
