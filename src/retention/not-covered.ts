/**
 * 人単位の削除 (/v1/privacy) が届かない保管庫と、 そこから消えるまでの最長日数 (純関数)。
 *
 * 削除の応答に載せ、 本人へ「どこに、 あと何日残りうるか」を伝えられるようにする
 * (spec/data/log-retention.md §4.2)。 `max_days` が null のものは Cc から消せない (期限も持たない)。
 *
 * SRP: 一覧と日数の計算だけ。 期間の値は policy とログ行の保持日数から受け取る。
 */

import type { RetentionPolicy } from "./policy.js";
import { SIDE_STORE_RETENTION_DAYS } from "./side-store-retention.js";

/** Postgres のバックアップの世代の日数の既定 (spec/data/log-retention.md §2)。 消した行は、 消す前の世代が消えるまで残る。 */
export const POSTGRES_BACKUP_GENERATION_DAYS = 3;

/** KVS のハッシュした ID のキーの最長 (25 時間。 spec/feature/kvs-signals.md の SPEC-CC-KVS-RATE-LIMIT) を日に切り上げたもの。 */
export const KVS_HASHED_KEY_MAX_DAYS = 2;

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
      note: "消した行の旧いページが WAL に残る。 毎晩の掃除のあとに切り詰める (観測・GLab の窓口・クラウド実行の台帳も同じ)。",
    },
    {
      store: "cloud_observation_runs / events (クラウド実行の手順の要約と質問)",
      max_days: SIDE_STORE_RETENTION_DAYS.cloudObservationBody,
      note: "要約や質問が人の依頼を引用していても、 人と結び付けて引けない。 実行の終わり (または最後の受信) から期限で本文が消える。",
    },
    {
      store: "aws_proposals (AWS 実行の提案の入力)",
      max_days: 1,
      note: "提案の入力は人と結び付けて引けない。 15 分の有効期限で行ごと消える。",
    },
    {
      store: "glab_unity_spec_drafts の下書き本文",
      max_days: SIDE_STORE_RETENTION_DAYS.glabDraftRow,
      note: "下書きは PR の中身から作るので PR の作者の文章を含みうるが、 人と結び付けて引けない。 判定から期限で本文が消え、 行も期限で消える。",
    },
    {
      store: "org_budget_ledger / org_budget_reservations (組織キー予算の台帳)",
      max_days: 180,
      note: "依頼者の印と人の段は外すが、 1 呼び出しの行 (時刻・会社と組織の段・モデル・費用) は会社・組織の額の監査のために残る。 台帳の保存期間で消える。",
    },
    {
      store: "org_budget_* の廃止した鍵の版の行",
      max_days: 180,
      note: "照合できなくなった鍵の版の HMAC を持つ行は、 本人の ID から引けない。 それぞれの表の期限 (依頼者の行は最後の使用から) で消える。",
    },
    {
      store: "SQLite の空き領域",
      max_days: 0,
      note: "secure_delete で、 消した行のページはその場でゼロ埋めする。 空き領域には残らない。",
    },
    {
      store: "DB・zip・アーカイブの複製とバックアップ",
      max_days: null,
      note: "Cc 自身はバックアップを取らない。 取る場合は元の保存期間より長く持たない運用とし、 削除はその複製の持ち主が行う。",
    },
    {
      store: "Postgres のバックアップ (Postgres へ切り替えた後)",
      max_days: POSTGRES_BACKUP_GENERATION_DAYS,
      note: "バックアップの世代の日数 (既定 3 日) だけ保存期間が延びる。",
    },
    {
      store: "KVS (garnet-app。 KVS を使うときだけ)",
      max_days: KVS_HASHED_KEY_MAX_DAYS,
      note: "KVS: 本文と生の ID なし。 ハッシュした ID のキーが最長 25 時間 (相談の上限に達した印)。 人ごとの削除は KVS を探さない。 KVS はディスクに書かず、 止めれば中身が消える。",
    },
    {
      store: "Revisor の状態 DB (PR の記録・審査レポート・Anatomia の解析・審査キュー・push handoff) とワーカーのログ",
      max_days: 365,
      note: "Revisor には人ごとの削除が無い。PR の作成者・セッション ID と、会話を引用しうる PR 本文・出典のリンクは、PR の起点 (マージ・クローズ、無ければ最後の更新) から 180 日で落ちる。審査レポート本文と解析は 90 日、終わった審査の job と push handoff の中身は 30 日、ワーカーのログは 14 日、PR の記録 (状態と判定の要約) は 1 年で消える。消した後もファイルの空き領域に残りうる。",
    },
    {
      store: "AI 事業者の側の記録 (Anthropic・OpenAI)",
      max_days: null,
      note: "相談の要求と応答は事業者の保存期間に従って事業者の側に残る。 Cc から消せない。",
    },
    {
      store: "AI 事業者へ送った仮名の ID (metadata.user_id / safety_identifier)",
      max_days: null,
      note: "依頼者の HMAC から別の鍵で作った値。 事業者の側に残り、 Cc から消せない (事業者の値から Cc の台帳は引けない)。",
    },
    {
      store: "AI 事業者の管理画面の使用量の記録 (Console など)",
      max_days: null,
      note: "組織のキーの使用量の記録は事業者の側にある。 Cc から消せない。",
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
