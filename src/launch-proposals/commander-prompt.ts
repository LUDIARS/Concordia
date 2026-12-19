/**
 * 司令塔への依頼文を組み立てる純関数 (CC-UL-INV-15 / CC-UL-INV-16 / CC-UL-INV-17)。
 *
 * - 同じ工程・本体・追加指示から常に同一の文面を生成する (LLM に書かせず決定的)。
 * - 入れない工程は「やらない」と明記する。
 * - 設計書の「工程の選択」の表と箇条書きに従う:
 *   - 設計: 仕様書のみ変更・コードは変えない。
 *   - 実装: 実行部隊 (Codex) へ委託し、Revisor への local PR を作る。
 *   - 反証: 実装したセッションとは別のセッションとして司令塔側 (Claude / Neon) が成果を壊しに行く。
 *           dots と Astra には任せない。反証ありなら実装へ差し戻し (最大 2 回)、超えたら人間の判断カード。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 工程の選択
 */

import { LAUNCH_STAGES, validateStages, type LaunchStage } from "./proposal-domain.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:841c875d */
import augurContract_c06df862 from './commander-prompt.contract.js'; /* augur-inject:contract-predicate:b9bf9338 */

export interface CommanderLaunchPromptInput {
  readonly stages: readonly LaunchStage[];
  readonly title: string;
  readonly body: string;
  readonly project?: string | null;
  readonly taskReference?: string | null;
  readonly note?: string | null;
}

const STAGE_LABELS: Record<LaunchStage, string> = {
  design: "設計",
  implement: "実装",
  refute: "反証",
};

function renderDesignSection(included: boolean): string {
  if (included) {
    return [
      "### 設計: 実施する",
      "- 司令塔が仕様書を書く・直す。コードは変えない。",
      "- 終わりの形: 仕様書の変更 (作業ブランチ) と、決めきれなかった点の一覧。",
    ].join("\n");
  }
  return [
    "### 設計: やらない",
    "- 設計工程はやらない。既にある仕様と依頼本文をそのまま後続工程の入力にする。",
  ].join("\n");
}

function renderImplementSection(included: boolean): string {
  if (included) {
    return [
      "### 実装: 実施する",
      "- 司令塔が実行部隊 (Codex) へ委託し、仕様どおりに作らせる。",
      "- 終わりの形: Revisor への local PR。",
    ].join("\n");
  }
  return [
    "### 実装: やらない",
    "- 実装工程はやらない。コードの実装や実装 PR の作成は行わない (設計だけなら仕様書で止め、反証だけなら既存のブランチや PR を対象にする)。",
  ].join("\n");
}

function renderRefuteSection(included: boolean): string {
  if (included) {
    return [
      "### 反証: 実施する",
      "- 実装したセッションとは別のセッションとして司令塔側 (Claude / Neon) が成果を壊しに行く (仕様と違う動き・通らない入力・抜けたテストを探す)。",
      "- dots と Astra には任せない。",
      "- 終わりの形: 反証あり (再現手順つき) または反証なし (試した内容つき)。",
      "- 反証ありのときは司令塔が実装へ差し戻す。差し戻しは最大 2 回まで。2 回を超えても解消しない場合は人間の判断カードにする。",
    ].join("\n");
  }
  return [
    "### 反証: やらない",
    "- 反証工程はやらない。反証セッションは起動せず、実装の PR をそのまま提出して終わる。",
  ].join("\n");
}

/** 選んだ工程・提案本体・追加指示から司令塔への依頼文を決定的に組み立てる。 */
export function buildCommanderLaunchPrompt(input: CommanderLaunchPromptInput): string {
  const normalizedStages = validateStages(input.stages);
  const selected = new Set(normalizedStages);
  const includedLabels = normalizedStages.map((stage) => STAGE_LABELS[stage]).join("・");
  const excludedStages = LAUNCH_STAGES.filter((stage) => !selected.has(stage));
  const excludedLabels = excludedStages.length > 0
    ? excludedStages.map((stage) => STAGE_LABELS[stage]).join("・")
    : "なし";

  const title = input.title.trim();
  const body = input.body.trim();
  const project = input.project?.trim() || "未指定";
  const taskReference = input.taskReference?.trim() || null;
  const note = input.note?.trim() || null;

  const lines: string[] = [
    "# 司令塔への依頼",
    "",
    `- 題名: ${title}`,
    `- プロジェクト: ${project}`,
    ...(taskReference ? [`- タスク参照: ${taskReference}`] : []),
    `- 実施する工程: ${includedLabels}`,
    `- 行わない工程: ${excludedLabels}`,
    "",
    "## 依頼本文",
    body,
  ];

  if (note) {
    lines.push("", "## 追加の指示", note);
  }

  lines.push(
    "",
    "## 工程の進め方",
    "",
    renderDesignSection(selected.has("design")),
    "",
    renderImplementSection(selected.has("implement")),
    "",
    renderRefuteSection(selected.has("refute")),
    "",
    "## 進捗の記録",
    "- 工程ごとの進み具合は既存のプランと進捗に記録する。",
  );

  return lines.join("\n");
}
// @ts-expect-error augur-inject
buildCommanderLaunchPrompt = contract(buildCommanderLaunchPrompt, { ...augurContract_c06df862, contractId: 'launch-proposals-C-2102', mode: 'observe', sample: 1, where: 'src/launch-proposals/commander-prompt.ts:77', rule: 'contract-wrap', id: 'c06df862' }); /* augur-inject:contract-wrap:c06df862 */
