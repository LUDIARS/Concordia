import { useEffect } from "react";
import { Link } from "react-router-dom";
import { api, fmtTs } from "../../api.js";
import type { RelaySessionHealth } from "../../api.js";
import { useLiveQuery } from "../../hooks/useWsEvent.js";

/** 停止の判定は 1 分周期なので、 画面も同じ間隔で取り直す。 */
const REFRESH_MS = 60_000;

const STATE_LABEL: Record<RelaySessionHealth["state"], string> = {
  stalled: "停止",
  pending: "猶予内",
  ok: "正常",
};

function shortId(sessionId: string): string {
  return sessionId.replace(/^lictor-/, "").slice(0, 8);
}

function ago(nowSec: number, ts: number | null): string {
  if (ts === null) return "—";
  const minutes = Math.max(0, Math.floor((nowSec - ts) / 60));
  return minutes < 60 ? `${minutes} 分前` : `${Math.floor(minutes / 60)} 時間前`;
}

/**
 * Discord への配達の状態 (spec/feature/discord-relay-health.md)。 止まっているセッションと猶予内のものだけを出し、
 * 正常なセッションは件数だけにする。 発言の本文は出さない。 C++ 版の Cc は、 セッションの代わりに Cc 自身の送り先を返す。
 */
export function RelayHealthSection() {
  const { data, error, refetch } = useLiveQuery(() => api.relayHealth(), []);
  useEffect(() => {
    const timer = setInterval(refetch, REFRESH_MS);
    return () => clearInterval(timer);
  }, [refetch]);

  if (error) {
    return (
      <section>
        <h2 className="text-base font-semibold mb-2">Discord 配達</h2>
        <div className="text-danger text-sm">配達の状態を取得できません: {error.message}</div>
      </section>
    );
  }
  if (!data) return null;
  const shown = data.sessions.filter((s) => s.state !== "ok");
  return (
    <section>
      <h2 className="text-base font-semibold mb-2">
        Discord 配達
        <span className="text-subtle text-xs ml-2">
          停止 {data.summary.stalled} / 猶予内 {data.summary.pending} / 正常 {data.summary.ok}
        </span>
      </h2>
      {shown.length === 0 ? (
        <div className="text-subtle text-sm">止まっているセッションはありません</div>
      ) : (
        <ul className="space-y-1 text-sm">
          {shown.map((s) => (
            <li key={s.sessionId} className="flex flex-wrap items-center gap-2">
              <span className={`rounded px-1.5 py-0.5 text-xs ${s.state === "stalled" ? "bg-danger/10 text-danger" : "bg-muted text-subtle"}`}>
                {STATE_LABEL[s.state]}
              </span>
              {s.label === undefined
                ? <Link to={`/sessions/${encodeURIComponent(s.sessionId)}`} className="underline">{shortId(s.sessionId)}</Link>
                : <span>{s.label || `チャンネル ${s.channelId ?? "不明"}`}</span>}
              <span>未配達 {s.undelivered} 件</span>
              <span className="text-subtle">最古 {ago(data.generatedAt, s.oldestUndeliveredTs)}</span>
              <span className="text-subtle">最後の配達 {s.lastDeliveredTs === null ? "—" : fmtTs(s.lastDeliveredTs)}</span>
              {s.likelyReasons.length > 0 && <span className="text-subtle">理由の分類: {s.likelyReasons.join(", ")}</span>}
            </li>
          ))}
        </ul>
      )}
    </section>
  );
}
