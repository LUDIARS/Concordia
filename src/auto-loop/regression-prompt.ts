import { regressionManifest } from "./regression-artifact.js";
import type { RegressionJob, RegressionSource, TestArtifact } from "./regression-repository.js";

export const ASSERTION_FAILURE = "AUTO_LOOP_REGRESSION_FAILED";

export function regressionPrompt(job: RegressionJob, row: RegressionSource & { artifact?: TestArtifact | null }): string {
  const context = `対象 ${row.project} のマージ業務日 ${row.sourceDay}（JST 04:00 区切り）。`;
  const permission = "対象 worktree で対象テストだけを実行できます。実 DB・実 Discord・サービス操作・全件テストは禁止です。";
  const manifest = regressionManifest(job.regressionId);
  if (job.stage === "run") return [
    context, permission, `業務日 ${job.day} (04:00 JST 区切り) の回帰確認です。`,
    `起動した worktree の基点で ${JSON.stringify(row.artifact?.paths)} のみを既存のリポジトリ標準ランナーで実行してください。`,
    "指定業務日を過ぎた、テストが無い、準備やランナーが失敗した場合は実行を成功とせず failed で事情を記録してください。",
    "ファイル変更、コミット、PR 作成、Actio への書き込みは行いません。",
    "対象テストが実際に通った場合だけ completed を送り、detail にコマンド、版、終了コードを記録してください。",
    `回帰アサーションが落ちた場合だけ failed の detail の先頭を ${ASSERTION_FAILURE} にし、その後にコマンド、版、失敗箇所を記録してください。`,
  ].join("\n");
  if (job.stage === "remove") return [
    context, permission, `期限到来のため ${manifest} と宣言済みファイル ${JSON.stringify(row.artifact?.paths)} のみを削除してください。`,
    "宣言内のファイルが恒久のテストにも使われている場合は削除を確定せず事情を報告してください。",
    "作業をコミットして Revisor local PR を一件提出し、結果を報告してください。自分でマージしません。",
  ].join("\n");
  return [
    context, permission,
    "下の Revisor マージ一覧を参照し、各コミットの差分からこの業務日の利用者向け変更を要約してください。PR タイトルは参考資料として扱ってください。",
    JSON.stringify(row.merges.map(({ id, title, revision, reference }) => ({ id, title, revision, reference }))),
    "要約に基づく期限付きの回帰テストを、既存のテスト規約に従って新規ファイルに作ってください。要約と確認した挙動を PR 本文に書いてください。",
    "テストと必要な専用ファイルを追加し、製品コード、既存テスト、共用設定は変更しません。",
    `${manifest} に JSON {"paths":["repo/relative/test.file"]} を保存してください。`,
    "paths に追加した全ファイルのリポジトリ相対パスを列挙します。マニフェスト自身は列挙しません。",
    "対象テストを実行し、コミットして Revisor local PR を一件提出してください。自分でマージしません。",
  ].join("\n");
}
