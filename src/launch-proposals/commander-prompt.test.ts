import { describe, expect, it } from "vitest";
import { buildCommanderLaunchPrompt } from "./commander-prompt.js";
import { InvalidLaunchProposalInputError } from "./proposal-domain.js";

const EXPECTED_ALL_STAGES = [
  "# 司令塔への依頼",
  "",
  "- 題名: 実装カードを導入する",
  "- プロジェクト: Concordia",
  "- タスク参照: actio:123",
  "- 実施する工程: 設計・実装・反証",
  "- 行わない工程: なし",
  "",
  "## 依頼本文",
  "段 2 の起動提案と実装カードを実装する。",
  "",
  "## 追加の指示",
  "既存カイゼンカードとの互換性を守ること。",
  "",
  "## 工程の進め方",
  "",
  "### 設計: 実施する",
  "- 司令塔が仕様書を書く・直す。コードは変えない。",
  "- 終わりの形: 仕様書の変更 (作業ブランチ) と、決めきれなかった点の一覧。",
  "",
  "### 実装: 実施する",
  "- 司令塔が実行部隊 (Codex) へ委託し、仕様どおりに作らせる。",
  "- 終わりの形: Revisor への local PR。",
  "",
  "### 反証: 実施する",
  "- 実装したセッションとは別のセッションとして司令塔側 (Claude / Neon) が成果を壊しに行く (仕様と違う動き・通らない入力・抜けたテストを探す)。",
  "- dots と Astra には任せない。",
  "- 終わりの形: 反証あり (再現手順つき) または反証なし (試した内容つき)。",
  "- 反証ありのときは司令塔が実装へ差し戻す。差し戻しは最大 2 回まで。2 回を超えても解消しない場合は人間の判断カードにする。",
  "",
  "## 進捗の記録",
  "- 工程ごとの進み具合は既存のプランと進捗に記録する。",
].join("\n");

describe("buildCommanderLaunchPrompt (CC-UL-INV-15 / CC-UL-INV-16 / CC-UL-INV-17)", () => {
  it("受け入れ条件 2: 同じ工程・本体・追加指示から固定の同一依頼文を生成する (順序違いでも同一)", () => {
    const input = {
      stages: ["design", "implement", "refute"] as const,
      title: "実装カードを導入する",
      body: "段 2 の起動提案と実装カードを実装する。",
      project: "Concordia",
      taskReference: "actio:123",
      note: "既存カイゼンカードとの互換性を守ること。",
    };

    const first = buildCommanderLaunchPrompt(input);
    const second = buildCommanderLaunchPrompt({
      ...input,
      stages: ["refute", "design", "implement"],
    });

    expect(first).toBe(EXPECTED_ALL_STAGES);
    expect(second).toBe(first);
  });

  it("入れない工程に「やらない」と明記し、反証の別セッション・dots/Astra 禁止・差し戻し最大 2 回を保持する", () => {
    const designOnly = buildCommanderLaunchPrompt({
      stages: ["design"],
      title: "設計のみ",
      body: "仕様を更新する。",
      project: "Concordia",
    });
    expect(designOnly).toContain("- 実施する工程: 設計");
    expect(designOnly).toContain("- 行わない工程: 実装・反証");
    expect(designOnly).toContain("### 設計: 実施する");
    expect(designOnly).toContain("### 実装: やらない");
    expect(designOnly).toContain("### 反証: やらない");
    expect(designOnly).not.toContain("## 追加の指示");

    const implementAndRefute = buildCommanderLaunchPrompt({
      stages: ["implement", "refute"],
      title: "実装と反証",
      body: "既存仕様に沿って作る。",
      project: "Concordia",
    });
    expect(implementAndRefute).toContain("### 設計: やらない");
    expect(implementAndRefute).toContain("### 実装: 実施する");
    expect(implementAndRefute).toContain("### 反証: 実施する");
    expect(implementAndRefute).toContain("実装したセッションとは別のセッション");
    expect(implementAndRefute).toContain("dots と Astra には任せない");
    expect(implementAndRefute).toContain("差し戻しは最大 2 回まで");
    expect(implementAndRefute).toContain("人間の判断カードにする");
  });

  it("工程 0 個や未知の工程名では例外を投げる", () => {
    expect(() =>
      buildCommanderLaunchPrompt({
        stages: [],
        title: "空",
        body: "本文",
      }),
    ).toThrow(InvalidLaunchProposalInputError);
  });
});
