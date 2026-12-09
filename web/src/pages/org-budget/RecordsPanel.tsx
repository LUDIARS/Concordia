/**
 * 台帳 (本文なし)・止めた記録・管理の記録の閲覧 (spec/feature/org-key-budget.md §6.4・§7.1)。 どれもページ送りする。
 */
import { useEffect, useState, type ReactNode } from "react";
import type { OkbAdminLogEntry, OkbLedgerEntry, OkbPage, OkbRefusal, OrgBudgetClient, PageQuery } from "../../lib/org-budget-api.js";
import { fmtTime, fmtUsd } from "../../lib/org-budget-format.js";
import { ErrorBox, Pager, Panel } from "./parts.js";

const PAGE_SIZE = 50;
type Kind = "ledger" | "refusals" | "log";
const TABS: { kind: Kind; label: string }[] = [
  { kind: "ledger", label: "台帳" },
  { kind: "refusals", label: "止めた記録" },
  { kind: "log", label: "管理の記録" },
];

export function RecordsPanel({ client }: { client: OrgBudgetClient }) {
  const [kind, setKind] = useState<Kind>("ledger");
  return (
    <Panel
      title="記録"
      description="台帳は呼び出しごとの使用 (発言の本文は持ちません)。止めた記録は上限などで断った呼び出し、管理の記録はこの画面での操作です。"
      actions={(
        <div role="tablist" className="flex gap-1 text-xs">
          {TABS.map((tab) => (
            <button key={tab.kind} type="button" role="tab" aria-selected={kind === tab.kind}
              className={`px-3 py-1 rounded ${kind === tab.kind ? "bg-accent text-white" : "border border-border"}`}
              onClick={() => setKind(tab.kind)}>
              {tab.label}
            </button>
          ))}
        </div>
      )}
    >
      {kind === "ledger" && (
        <PagedRecords key="ledger" load={(page) => client.ledger(page).then((r) => ({ ...r, rows: r.entries }))} render={(rows: OkbLedgerEntry[]) => <LedgerTable rows={rows} />} />
      )}
      {kind === "refusals" && (
        <PagedRecords key="refusals" load={(page) => client.refusals(page).then((r) => ({ ...r, rows: r.refusals }))} render={(rows: OkbRefusal[]) => <RefusalTable rows={rows} />} />
      )}
      {kind === "log" && (
        <PagedRecords key="log" load={(page) => client.adminLog(page).then((r) => ({ ...r, rows: r.entries }))} render={(rows: OkbAdminLogEntry[]) => <AdminLogTable rows={rows} />} />
      )}
    </Panel>
  );
}

function PagedRecords<T>({ load, render }: { load: (page: PageQuery) => Promise<OkbPage & { rows: T[] }>; render: (rows: T[]) => ReactNode }) {
  const [offset, setOffset] = useState(0);
  const [rows, setRows] = useState<T[]>([]);
  const [total, setTotal] = useState(0);
  const [error, setError] = useState<unknown>(null);

  useEffect(() => {
    let cancelled = false;
    load({ limit: PAGE_SIZE, offset })
      .then((page) => {
        if (cancelled) return;
        setRows(page.rows);
        setTotal(page.total);
        setError(null);
      })
      .catch((e) => { if (!cancelled) setError(e); });
    return () => { cancelled = true; };
    // load は描画ごとに作り直されるので、 ページの位置が変わったときだけ取り直す。
  }, [offset]);

  return (
    <div className="space-y-2">
      <Pager total={total} offset={offset} pageSize={PAGE_SIZE} onChange={setOffset} />
      <ErrorBox error={error} />
      {rows.length === 0 && !error ? <div className="text-xs text-subtle">記録はまだありません。</div> : <div className="overflow-x-auto">{render(rows)}</div>}
    </div>
  );
}

const th = "pr-3 py-1 font-normal whitespace-nowrap";
const td = "pr-3 py-1 align-top whitespace-nowrap";

function LedgerTable({ rows }: { rows: OkbLedgerEntry[] }) {
  return (
    <table className="w-full text-xs">
      <thead className="text-subtle text-left">
        <tr>
          <th className={th}>日時</th><th className={th}>種類</th><th className={th}>会社の段</th><th className={th}>枠</th><th className={th}>モデル</th>
          <th className={`${th} text-right`}>入力</th><th className={`${th} text-right`}>出力</th><th className={`${th} text-right`}>キャッシュ</th>
          <th className={`${th} text-right`}>USD</th><th className={`${th} text-right`}>回</th>
        </tr>
      </thead>
      <tbody>
        {rows.map((row) => (
          <tr key={row.id} className="border-t border-border">
            <td className={td}>{fmtTime(row.at)}</td>
            <td className={td}>{row.launch_kind}</td>
            <td className={td}>{row.company_tier}</td>
            <td className={td}>{row.subject_tier}</td>
            <td className={td}>{row.vendor} / {row.model}</td>
            <td className={`${td} text-right`}>{row.input_tokens.toLocaleString("en-US")}</td>
            <td className={`${td} text-right`}>{row.output_tokens.toLocaleString("en-US")}</td>
            <td className={`${td} text-right`}>{(row.cache_read_tokens + row.cache_write_tokens).toLocaleString("en-US")}</td>
            <td className={`${td} text-right`}>{fmtUsd(row.usd)}{row.estimated ? " (見積もり)" : ""}</td>
            <td className={`${td} text-right`}>{row.turns}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

function RefusalTable({ rows }: { rows: OkbRefusal[] }) {
  return (
    <table className="w-full text-xs">
      <thead className="text-subtle text-left">
        <tr>
          <th className={th}>最後</th><th className={th}>理由</th><th className={th}>場所</th><th className={th}>段</th><th className={th}>会社</th>
          <th className={`${th} text-right`}>回数</th><th className={th}>最初</th>
        </tr>
      </thead>
      <tbody>
        {rows.map((row) => (
          <tr key={row.id} className="border-t border-border">
            <td className={td}>{fmtTime(row.last_at)}</td>
            <td className={td}>{row.reason}</td>
            <td className={td}>{row.stage}</td>
            <td className={td}>{row.tier_key ?? "-"}</td>
            <td className={td}>{row.company_id ?? "-"}</td>
            <td className={`${td} text-right`}>{row.count}</td>
            <td className={td}>{fmtTime(row.first_at)}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

const json = (value: unknown): string => (value === null || value === undefined ? "-" : JSON.stringify(value));

function AdminLogTable({ rows }: { rows: OkbAdminLogEntry[] }) {
  return (
    <table className="w-full text-xs">
      <thead className="text-subtle text-left">
        <tr><th className={th}>日時</th><th className={th}>操作</th><th className={th}>対象</th><th className={th}>理由</th><th className={th}>前 → 後</th></tr>
      </thead>
      <tbody>
        {rows.map((row) => (
          <tr key={row.id} className="border-t border-border">
            <td className={td}>{fmtTime(row.at)}</td>
            <td className={td}>{row.action}</td>
            <td className={td}>{row.target}</td>
            <td className="pr-3 py-1 align-top">{row.reason || "-"}</td>
            <td className="py-1 align-top">
              <details>
                <summary className="cursor-pointer text-subtle">値を見る</summary>
                <pre className="whitespace-pre-wrap break-all font-mono text-[11px]">{json(row.before)}{"\n→ "}{json(row.after)}</pre>
              </details>
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}
