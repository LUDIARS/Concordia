/**
 * Issue 経路のモデル選定に必要な I/O (テンプレ一覧) を集めて dispatch の `selectModel` に差せる形にする。
 *
 * 判断そのものは issue-model-selection.ts の純関数。Issue からの起動は他人起点 (origin=other) なので、
 * 個人契約の週間残量では振り分けない。本文のモデル指定だけを採り、無ければテンプレ既定 (null) にする
 * (neco 決定 2026-12-06、spec/feature/personal-contract-auto-stop.md)。
 *
 * @implements spec/feature/github-issue-workflow.md — モデル選定
 */

import type { DelegationTemplateRow } from "../db/delegation-repo.js";
import { forumModelChoices } from "../delegation/forum-model-selection.js";
import { selectIssueBodyModel, type IssueModelSelection } from "./issue-model-selection.js";

export interface IssueModelResolverDeps {
  listTemplates: () => readonly DelegationTemplateRow[] | Promise<readonly DelegationTemplateRow[]>;
  log: { warn: (message: string) => void; info?: (message: string) => void };
}

/**
 * 起動候補は delegation テンプレ (opus-mid / sol-mid 等) が正本。 SQLite の
 * `is_active: number` を forum 側の boolean 形へ寄せてから候補解決に渡す。
 * @implements spec/feature/github-issue-workflow.md — モデル選定
 */
export function createIssueModelResolver(
  deps: IssueModelResolverDeps,
): (input: { issueBody: string }) => Promise<IssueModelSelection | null> {
  return async ({ issueBody }) => {
    const choices = forumModelChoices(
      (await deps.listTemplates()).map((template) => ({
        call_name: template.call_name,
        is_active: template.is_active === 1,
        emoji: template.emoji,
        target_provider: template.target_provider,
        model: template.model,
      })),
    );
    if (choices.length === 0) return null;
    return selectIssueBodyModel(issueBody, choices);
  };
}
