/**
 * 反映確認 (spec/feature/bug-bounty.md §7)。
 *
 * - デプロイ (service-deployed-notify) が Revisor から取った変更に `fix_pr` が含まれていれば、その報告を
 *   `deployed` にする。 同じデプロイは台帳 (code, current_hash) が 1 回しか処理しないので反映確認も 1 回。
 * - 権限者は根拠付きで手動クローズできる。 Actio のタスクが done になっただけでは閉じず、権限者へ 1 回だけ知らせる
 *   (CC-BOUNTY-INV-09)。
 * - 受付口への返信が届かなくても、反映は取り消さない (CC-INV-06)。
 * - AI の利用枠を報奨として渡す仕組み (個人の AI 予算の報酬分) は外した (spec/feature/org-key-budget.md §12 の D5)。
 *
 * @implements SPEC-BOUNTY-CLOSE
 */

import type { BountyReportRow } from "../db/bounty-reports-repo.js";
import { authorityNotice, deployedReplyMessage } from "./messages.js";
import type {
  BountyActioPort,
  BountyLedger,
  BountyNotifierPort,
  BountyReporterLookup,
} from "./ports.js";
import { decideBountyTransition, type BountyReportStatus } from "./report-state.js";
import { displayPublicName } from "./reporter.js";

const CLOSABLE: readonly BountyReportStatus[] = ["fix_pending", "fixing", "fix_submitted"];
export const MAX_CLOSE_EVIDENCE_CHARS = 1000;

/** デプロイ通知の「解決したバグ報告」の 1 行 (service-deployed-notify が組み立てる)。 */
export interface BountyResolvedReport {
  reportId: string;
  title: string;
  reporter: string;
}

export type BountyCloseError = "report_not_found" | "not_closable" | "evidence_required" | "state_changed";

export interface BountyCloseDeps {
  ledger: BountyLedger;
  reporters: BountyReporterLookup;
  actio: BountyActioPort;
  notifier: BountyNotifierPort;
  now?: () => number;
  log?: { info: (message: string) => void; warn: (message: string) => void };
}

export class BountyCloseService {
  private readonly now: () => number;

  constructor(private readonly deps: BountyCloseDeps) {
    this.now = deps.now ?? Date.now;
  }

  /**
   * デプロイで反映した報告を閉じる。 `pullRequests` は Revisor の変更一覧の PR 番号。
   * 返すのは通知に載せる行 (題名と公開名だけ。 原文と受付口を含めない)。
   */
  async onDeployed(input: { project: string; code: string; hash: string; pullRequests: readonly number[] }): Promise<BountyResolvedReport[]> {
    const prs = input.pullRequests.map((number) => String(number));
    const resolved: BountyResolvedReport[] = [];
    for (const report of await this.deps.ledger.listAwaitingDeployByFixPr(input.project, prs)) {
      const closed = await this.close(report, { kind: "deploy", code: input.code, hash: input.hash });
      if (closed) resolved.push(await this.resolvedRow(closed));
    }
    return resolved;
  }

  /** 権限者の手動クローズ (`/bug close` / WebUI)。 根拠必須。 */
  async manualClose(input: { reportId: string; actor: string; evidence: string }):
    Promise<{ ok: true } | { ok: false; error: BountyCloseError }> {
    const evidence = input.evidence.trim().slice(0, MAX_CLOSE_EVIDENCE_CHARS);
    if (!evidence || !input.actor.trim()) return { ok: false, error: "evidence_required" };
    const report = await this.deps.ledger.find(input.reportId);
    if (!report) return { ok: false, error: "report_not_found" };
    if (!CLOSABLE.includes(report.status)) return { ok: false, error: "not_closable" };
    const closed = await this.close(report, { kind: "manual", reason: evidence, actor: input.actor });
    return closed ? { ok: true } : { ok: false, error: "state_changed" };
  }

  /** 定期の処理: Actio のタスクが done になった報告を権限者へ 1 回だけ知らせる (自動では閉じない)。 */
  async tick(): Promise<void> {
    for (const report of await this.deps.ledger.listByStatus(CLOSABLE, 100)) {
      if (!report.actio_task_ref || !report.project_code || report.actio_done_notified_at !== null) continue;
      const status = await this.deps.actio.taskStatus({
        taskRef: report.actio_task_ref, project: report.project_code, subsidiaryId: report.subsidiary_id,
      }).catch(() => null);
      if (status !== "done") continue;
      const now = this.now();
      const marked = await this.deps.ledger.update({
        id: report.id,
        patch: { actio_done_notified_at: now },
        event: { kind: "notified", to_value: "actio_done_authority", actor_kind: "system" },
      }, now);
      if (marked) await this.deps.notifier.notifyAuthority(authorityNotice("actio_done", report.id)).catch(() => false);
    }
  }

  private async close(
    report: BountyReportRow,
    evidence: { kind: "deploy"; code: string; hash: string } | { kind: "manual"; reason: string; actor: string },
  ): Promise<BountyReportRow | null> {
    if (!decideBountyTransition({ from: report.status, to: "deployed", deploymentEvidence: evidence }).ok) return null;
    const now = this.now();
    const changed = await this.deps.ledger.transition({
      id: report.id,
      from: report.status,
      to: "deployed",
      patch: evidence.kind === "deploy"
        ? { deploy_code: evidence.code, deploy_hash: evidence.hash, deployed_at: now }
        : { close_evidence: evidence.reason, closed_by: evidence.actor, deployed_at: now },
      event: evidence.kind === "deploy"
        ? { kind: "deployed", actor_kind: "system", actor_id: `${evidence.code}@${evidence.hash.slice(0, 12)}` }
        : { kind: "deployed", actor_kind: "human", actor_id: evidence.actor },
    }, now);
    if (!changed) return null;
    const closed = (await this.deps.ledger.find(report.id))!;
    const delivered = await this.deps.notifier.replyToReporter(closed, deployedReplyMessage({
      reportId: closed.id,
      title: closed.public_title,
    })).catch(() => false);
    await this.deps.ledger.recordEvent(closed.id, {
      kind: "notified", to_value: delivered ? "deployed_delivered" : "deployed_failed", actor_kind: "system",
    }, this.now());
    return closed;
  }

  private async resolvedRow(report: BountyReportRow): Promise<BountyResolvedReport> {
    const named = report.reporter_kind === "person" ? report.reporter_id : report.recipient_reporter_id;
    const publicName = named ? (await this.deps.reporters.find(named))?.public_name ?? null : null;
    return {
      reportId: report.id,
      title: report.public_title ?? "(題名なし)",
      reporter: displayPublicName({ kind: report.reporter_kind, publicName }),
    };
  }
}
