/**
 * 人単位の削除 (/v1/privacy) が届かない保管庫と、 そこから消えるまでの最長日数 (純関数)。
 *
 * 削除の応答に載せ、 本人へ「どこに、 あと何日残りうるか」を伝えられるようにする
 * (spec/data/log-retention.md §4.2)。 `max_days` が null のものは Cc から消せない (期限も持たない)。
 *
 * SRP: 一覧と日数の計算だけ。 期間の値は policy とログ行の保持日数から受け取る。
 */

import type { RetentionPolicy } from "./policy.js";

export interface NotCoveredStore {
  readonly store: string;
  /** 期限での削除までの最長日数。 Cc から消せないものは null。 */
  readonly max_days: number | null;
  readonly note: string;
}

export function notCoveredStores(policy: RetentionPolicy, logRowRetentionDays: number): NotCoveredStore[] {
  return [
    {
      store: "transcript_logs / session_messages (AI の応答・転記)",
      max_days: logRowRetentionDays,
      note: "AI の応答や転記がその人の発言を引用していても、 人の発言としては識別できない。 ログ行の保持日数で消える。",
    },
    {
      store: "log-archive/*.zip",
      max_days: policy.logArchiveDays,
      note: "刈ったログ行の zip。 中身を書き換えないので、 zip ごと期限で消える。",
    },
    {
      store: "logs/channel-archives/*.md",
      max_days: policy.channelArchiveDays,
      note: "消したセッションチャンネルの全文。 ファイルの最終日から期限で消える。",
    },
    {
      store: "delegation_runs.rendered_prompt / delegation-prompts/*.md",
      max_days: policy.humanMessageBodyDays,
      note: "委託の初回指示に依頼文が入ることがある。 人と結び付けて引けないので期限で消える。",
    },
    {
      store: "cost_one_shot_calls.prompt",
      max_days: policy.oneShotPromptDays,
      note: "単発の LLM 呼び出しのプロンプト。 期限で本文が消える。",
    },
    {
      store: "SQLite の WAL",
      max_days: 1,
      note: "消した行の旧いページが WAL に残る。 毎晩の掃除のあとに切り詰める。",
    },
    {
      store: "拠点 (federation) 側の Cc",
      max_days: null,
      note: "拠点へ転送した発言は拠点の DB にある。 拠点の管理者に同じ削除を依頼する。",
    },
    {
      store: "Praeforma の仕様フラグメント",
      max_days: null,
      note: "人の指示の本文を記録している (ID・表示名は送っていない)。 Praeforma 側で消す。",
    },
    {
      store: "Discord / Slack 本体",
      max_days: null,
      note: "元の発言はプラットフォーム側にある。 本人が消すか、 プラットフォームへ依頼する。",
    },
  ];
}
