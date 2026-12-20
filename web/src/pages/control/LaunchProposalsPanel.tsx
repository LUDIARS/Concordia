/**
 * Web `/control` の実装カード欄 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
 *
 * - 提案の依頼本文を承認前に全文読める形で表示する。
 * - 工程 3 つ (設計・実装・反証、既定はすべて ON)、司令塔 (Claude / Neon)、追加の指示を選んで
 *   「実行」または「見送る」を管理トークン (`sendWithAdminToken`) 付きで送る。
 * - 起動に失敗した提案 (`launch_failed`) はエラー理由を表示し、黙って `pending` に戻さない。
 */
import { useState } from "react";
import { ReconnectingStatus } from "../../components/ReconnectingStatus.js";
import {
  ApiError,
  controlApi,
  type LaunchCommander,
  type LaunchExecutionTargetView,
  type LaunchProposalKind,
  type LaunchProposalList,
  type LaunchProposalState,
  type LaunchProposalView,
  type LaunchStage,
  type LaunchTarget,
} from "./controlApi.js";
import { MorningCheckSection } from "./MorningCheckSection.js";
import { usePolling } from "./usePolling.js";

const STAGE_OPTIONS: ReadonlyArray<{ value: LaunchStage; label: string; description: string }> = [
  { value: "design", label: "設計", description: "仕様書のみ変更 (コード不変)" },
  { value: "implement", label: "実装", description: "実行部隊 Codex へ委託し local PR" },
  { value: "refute", label: "反証", description: "別セッションの司令塔側が壊しに行く" },
];

const DEFAULT_STAGES: readonly LaunchStage[] = ["design", "implement", "refute"];

const DEFAULT_TARGETS: readonly LaunchExecutionTargetView[] = [
  {
    target: "hq-pc",
    kind: "hq-pc",
    label: "本社 PC (hq-pc)",
    site_id: null,
    selectable: true,
    reason: null,
  },
];

const KIND_LABEL: Record<LaunchProposalKind, string> = {
  "owner-task": "本人のタスク",
  "kaizen-fix": "カイゼン",
  "agent-request": "出し手の依頼",
};

const STATE_LABEL: Record<LaunchProposalState, string> = {
  pending: "確認待ち",
  site_pending: "拠点で承認待ち",
  approved: "承認済み",
  launched: "起動済み",
  launch_failed: "起動失敗",
  dismissed: "見送り",
  expired: "期限切れ",
};

const TARGET_REASON_LABEL: Record<string, string> = {
  site_inactive: "失効済み",
  site_disconnected: "未接続",
  hq_owner_unknown: "本社持ち主未設定",
  site_owner_unknown: "拠点持ち主未確認",
  owner_mismatch: "持ち主不一致",
};

function describeTargetReason(reason: string | null): string {
  if (!reason) return "選択不可";
  return TARGET_REASON_LABEL[reason] ?? reason;
}

function initialTargetFor(
  proposal: LaunchProposalView,
  targets: readonly LaunchExecutionTargetView[],
): LaunchTarget {
  if (
    proposal.selected_target
    && targets.some((item) => item.target === proposal.selected_target && item.selectable)
  ) {
    return proposal.selected_target;
  }
  return "hq-pc";
}

function ProposalCard({
  proposal,
  targets,
  onMutated,
}: {
  proposal: LaunchProposalView;
  targets: readonly LaunchExecutionTargetView[];
  onMutated: () => void;
}) {
  const initialStages = proposal.selected_stages && proposal.selected_stages.length > 0
    ? proposal.selected_stages
    : DEFAULT_STAGES;
  const [stages, setStages] = useState<LaunchStage[]>([...initialStages]);
  const [commander, setCommander] = useState<LaunchCommander>(proposal.selected_commander ?? "claude");
  const [target, setTarget] = useState<LaunchTarget>(() => initialTargetFor(proposal, targets));
  const [note, setNote] = useState(proposal.run_note ?? "");
  const [dismissReason, setDismissReason] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);

  const selectedTargetOption = targets.find((item) => item.target === target);
  const isSiteTarget = target.startsWith("site:");
  const unavailableSites = targets.filter((item) => item.kind === "site" && !item.selectable);

  const toggleStage = (stage: LaunchStage) => {
    setStages((prev) =>
      prev.includes(stage) ? prev.filter((item) => item !== stage) : [...prev, stage],
    );
  };

  const handleRun = async () => {
    setError(null);
    if (stages.length === 0) {
      setError("工程を 1 つ以上選んでください。");
      return;
    }
    if (selectedTargetOption && !selectedTargetOption.selectable) {
      setError(`選択した実行先は使用できません (${describeTargetReason(selectedTargetOption.reason)})。`);
      return;
    }
    setBusy(true);
    try {
      await controlApi.runLaunchProposal(proposal.id, {
        stages,
        commander,
        target,
        ...(note.trim() ? { note: note.trim() } : {}),
      });
      onMutated();
    } catch (err) {
      setError(err instanceof Error ? err.message : String(err));
      onMutated();
    } finally {
      setBusy(false);
    }
  };

  const handleDismiss = async () => {
    setError(null);
    setBusy(true);
    try {
      await controlApi.dismissLaunchProposal(proposal.id, dismissReason);
      onMutated();
    } catch (err) {
      setError(err instanceof Error ? err.message : String(err));
    } finally {
      setBusy(false);
    }
  };

  return (
    <article className="border border-border rounded p-4 space-y-3" data-proposal-id={proposal.id}>
      <div className="flex flex-wrap items-center gap-2 text-xs">
        <span className="rounded bg-surface px-2 py-0.5 font-medium">{KIND_LABEL[proposal.kind]}</span>
        <span className="rounded border border-border px-2 py-0.5">{STATE_LABEL[proposal.state]}</span>
        {proposal.hq_proposal_id && (
          <span className="rounded border border-accent/50 px-2 py-0.5 text-accent">本社から転送</span>
        )}
        {proposal.project && <span className="text-subtle">プロジェクト: {proposal.project}</span>}
        {proposal.issuer && <span className="text-subtle">出し手: {proposal.issuer}</span>}
        {proposal.task_reference && <span className="text-subtle">タスク: {proposal.task_reference}</span>}
        <span className="text-subtle">実行先: {selectedTargetOption?.label ?? target}</span>
      </div>

      <h3 className="text-base font-semibold">{proposal.title}</h3>

      <div className="rounded bg-surface/60 border border-border p-3">
        <div className="text-xs text-subtle mb-1">依頼本文</div>
        <pre className="whitespace-pre-wrap break-words text-sm font-sans">{proposal.body}</pre>
      </div>

      {proposal.state === "launch_failed" && (
        <p role="alert" className="rounded border border-red-500/40 bg-red-500/10 p-2 text-sm text-red-400">
          起動失敗: {proposal.launch_error ?? "理由不明"}
        </p>
      )}

      <fieldset className="space-y-1">
        <legend className="text-xs font-medium text-subtle">実施する工程</legend>
        <div className="flex flex-wrap gap-4 text-sm">
          {STAGE_OPTIONS.map((option) => (
            <label key={option.value} className="flex items-center gap-1.5">
              <input
                type="checkbox"
                checked={stages.includes(option.value)}
                disabled={busy}
                onChange={() => toggleStage(option.value)}
              />
              <span>{option.label}</span>
              <span className="text-xs text-subtle">({option.description})</span>
            </label>
          ))}
        </div>
      </fieldset>

      <div className="flex flex-wrap gap-4 items-end text-sm">
        <label className="flex flex-col gap-1">
          <span className="text-xs text-subtle">実行先</span>
          <select
            aria-label="実行先"
            value={target}
            disabled={busy}
            onChange={(e) => setTarget(e.target.value as LaunchTarget)}
            className="bg-surface border border-border rounded px-2 py-1"
          >
            {targets.map((option) => (
              <option
                key={option.target}
                value={option.target}
                disabled={!option.selectable}
              >
                {option.selectable
                  ? option.label
                  : `${option.label} (${describeTargetReason(option.reason)} — 選択不可)`}
              </option>
            ))}
          </select>
        </label>

        <label className="flex flex-col gap-1">
          <span className="text-xs text-subtle">司令塔</span>
          <select
            aria-label="司令塔"
            value={commander}
            disabled={busy}
            onChange={(e) => setCommander(e.target.value as LaunchCommander)}
            className="bg-surface border border-border rounded px-2 py-1"
          >
            <option value="claude">Claude</option>
            <option value="neon">Neon</option>
          </select>
        </label>

        <label className="flex-1 min-w-[220px] flex flex-col gap-1">
          <span className="text-xs text-subtle">追加の指示 (任意)</span>
          <textarea
            aria-label="追加の指示"
            rows={2}
            value={note}
            disabled={busy}
            onChange={(e) => setNote(e.target.value)}
            placeholder="司令塔への補足があれば入力"
            className="bg-surface border border-border rounded px-2 py-1 text-sm"
          />
        </label>
      </div>

      {isSiteTarget && (
        <p className="text-xs text-subtle">
          拠点へ提案を転送し、拠点の実装カードで承認後に起動します (本社側では券を作りません)。
        </p>
      )}

      {unavailableSites.length > 0 && (
        <p className="text-xs text-subtle">
          選択不可の拠点:{" "}
          {unavailableSites
            .map((site) => `${site.label} (${describeTargetReason(site.reason)})`)
            .join(" / ")}
        </p>
      )}

      {proposal.state === "pending" && (
        <label className="block text-sm">
          <span className="text-xs text-subtle">見送り理由 (任意)</span>
          <input
            aria-label="見送り理由"
            value={dismissReason}
            disabled={busy}
            onChange={(e) => setDismissReason(e.target.value)}
            className="mt-1 w-full bg-surface border border-border rounded px-2 py-1 text-sm"
          />
        </label>
      )}

      {error && (
        <p role="alert" className="text-sm text-red-400">
          {error}
        </p>
      )}

      <div className="flex flex-wrap gap-2">
        <button
          type="button"
          disabled={busy}
          onClick={() => { void handleRun(); }}
          className="bg-accent text-white rounded px-4 py-1.5 text-sm font-medium disabled:opacity-50"
        >
          {isSiteTarget ? "拠点へ転送" : proposal.state === "launch_failed" ? "再実行" : "実行"}
        </button>
        {proposal.state === "pending" && (
          <button
            type="button"
            disabled={busy}
            onClick={() => { void handleDismiss(); }}
            className="border border-border rounded px-4 py-1.5 text-sm hover:bg-surface disabled:opacity-50"
          >
            見送る
          </button>
        )}
      </div>
    </article>
  );
}

export function LaunchProposalsPanel({ onChanged }: { onChanged?: () => void }) {
  const [manualData, setManualData] = useState<LaunchProposalList | null>(null);
  const [manualError, setManualError] = useState<string | null>(null);
  const [showResolved, setShowResolved] = useState(false);

  const polling = usePolling((signal) => controlApi.launchProposals(signal), 15_000);
  const data = polling.data ?? manualData;
  const effectiveError = polling.error ?? manualError;

  const isAuthPromptNeeded = effectiveError !== null
    && (effectiveError.includes("admin_token_required") || effectiveError.includes("admin_token_mismatch"));

  const reloadAll = () => {
    polling.reload();
    onChanged?.();
  };

  const handleUnlock = async () => {
    setManualError(null);
    try {
      const next = await controlApi.launchProposals(undefined, { promptToken: true });
      setManualData(next);
      polling.reload();
    } catch (err) {
      setManualError(err instanceof ApiError ? err.message : String(err));
    }
  };

  const proposals = data?.proposals ?? [];
  const targets = data?.targets && data.targets.length > 0 ? data.targets : DEFAULT_TARGETS;
  const pending = proposals.filter((p) => p.state === "pending");
  const failed = proposals.filter((p) => p.state === "launch_failed");
  const actionableCount = pending.length + failed.length;
  const sitePending = proposals.filter((p) => p.state === "site_pending");
  const resolved = proposals.filter(
    (p) => p.state !== "pending" && p.state !== "launch_failed" && p.state !== "site_pending",
  );

  return (
    <section className="space-y-3" aria-label="実装カード">
      <div className="flex items-baseline justify-between gap-3">
        <h2 className="text-lg font-semibold">
          実装カード {data ? `(${actionableCount})` : ""}
        </h2>
        {resolved.length > 0 && (
          <button
            type="button"
            className="text-sm underline"
            aria-pressed={showResolved}
            onClick={() => setShowResolved((prev) => !prev)}
          >
            {showResolved ? "処理済みを隠す" : `処理済み ${resolved.length} 件`}
          </button>
        )}
      </div>

      {polling.reconnecting ? (
        <ReconnectingStatus />
      ) : isAuthPromptNeeded ? (
        <div className="flex flex-wrap items-center gap-3 rounded border border-border p-3 text-sm">
          <span>実装カードの閲覧と実行には管理トークンが必要です。</span>
          <button
            type="button"
            onClick={() => { void handleUnlock(); }}
            className="border border-border rounded px-3 py-1 hover:bg-surface"
          >
            管理トークンを入力して読み込む
          </button>
        </div>
      ) : effectiveError ? (
        <p role="alert" className="text-amber-400 text-sm">
          実装カードを取得できません: {effectiveError}
        </p>
      ) : null}

      {data && (
        <MorningCheckSection
          proposals={proposals}
          renderProposal={(proposal) => (
            <ProposalCard key={proposal.id} proposal={proposal} targets={targets} onMutated={reloadAll} />
          )}
        />
      )}

      {data && failed.length > 0 && (
        <section className="space-y-3 pt-2 border-t border-border" aria-label="起動失敗の提案">
          <h3 className="text-sm font-medium text-subtle">起動失敗 ({failed.length})</h3>
          {failed.map((proposal) => (
            <ProposalCard key={proposal.id} proposal={proposal} targets={targets} onMutated={reloadAll} />
          ))}
        </section>
      )}

      {sitePending.length > 0 && (
        <div className="space-y-2 pt-2 border-t border-border" aria-label="拠点で承認待ち">
          <h3 className="text-sm font-medium text-subtle">拠点で承認待ち ({sitePending.length})</h3>
          {sitePending.map((proposal) => (
            <article
              key={proposal.id}
              data-proposal-id={proposal.id}
              className="border border-border rounded p-3 text-sm space-y-1"
            >
              <div className="flex flex-wrap items-center gap-2 text-xs text-subtle">
                <span className="rounded bg-surface px-2 py-0.5 font-medium">{KIND_LABEL[proposal.kind]}</span>
                <span className="rounded border border-border px-2 py-0.5">{STATE_LABEL[proposal.state]}</span>
                {proposal.target_site_id && <span>実行先拠点: {proposal.target_site_id}</span>}
                {proposal.project && <span>{proposal.project}</span>}
              </div>
              <div className="font-medium">{proposal.title}</div>
              <p className="text-xs text-subtle">
                拠点の実装カードで持ち主が承認すると起動します (本社側では券を発行していません)。
              </p>
            </article>
          ))}
        </div>
      )}

      {showResolved && resolved.length > 0 && (
        <div className="space-y-2 pt-2 border-t border-border">
          <h3 className="text-sm font-medium text-subtle">処理済みの提案</h3>
          {resolved.map((proposal) => (
            <div key={proposal.id} className="border border-border rounded p-3 text-sm space-y-1">
              <div className="flex flex-wrap gap-2 text-xs text-subtle">
                <span>{KIND_LABEL[proposal.kind]}</span>
                <span>{STATE_LABEL[proposal.state]}</span>
                {proposal.project && <span>{proposal.project}</span>}
                {proposal.launched_session_id && <span>session: {proposal.launched_session_id}</span>}
              </div>
              <div className="font-medium">{proposal.title}</div>
              {proposal.dismiss_reason && (
                <div className="text-xs text-subtle">理由: {proposal.dismiss_reason}</div>
              )}
            </div>
          ))}
        </div>
      )}
    </section>
  );
}
