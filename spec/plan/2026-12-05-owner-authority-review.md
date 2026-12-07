---
type: plan
title: "Concordia 現在地レビュー — 本人の権限と判断で動く AI ハーモナイザーへ"
service: concordia
domain: governance
status: draft
tags:
  - review
  - governance
  - terms
  - discord
  - harmonizer
related:
  - ux/product.md
  - architecture/ddd.md
  - feature/staff-roster.md
  - feature/participants.md
updated: 2026-12-06
---

# Concordia 現在地レビュー — 本人の権限と判断で動く AI ハーモナイザーへ

## この文書について

> **2026-12-06 追記**: このレビューの後、neco の決定 D7 (2026-12-05、別アカウント方針) で、Cc が起動する処理 (組織起点・他人起点・無人の処理、Cc 自身の推論) は組織名義の API キーで動かすことになり、Volunteer は廃止になった。下の提案のうち、個人契約での無人実行や「中央は AI を呼ばない」に関する部分は上書きされている。現行の設計は [設計案 v0.5](./2026-12-05-distributed-execution-design.md) を見る。本文はレビュー時点のまま残す。

> **2026-12-06 追記 (v0.5)**: 設計案 v0.5 で、このレビューの各指摘の扱いが決まった。結論 1〜7 と「neco に決めてもらうこと」をどう扱ったか、どの PR で直したか、何が残るかは、設計案の [第 4 部 §6 現在地レビューの指摘の扱い](./2026-12-05-distributed-execution-design.md#6-現在地レビューの指摘の扱い) の対応表にある。実装の現在地は同じく第 4 部 §1、残りの課題は §4。

neco の次の指示を受けて、設計を変える前に Concordia (Cc) の現在地をレビューした。設計案ではない。

> ConcordiaをAnthoropicの規約に従い、「他者のタスクや依頼に対して、私の権限と判断を持ってすべての動作が行われる」ように調整し、DiscordBotの挙動をそれに合わせて調整する。「自分のAIとの会話を共有しつつ動かすこと」を目的にする。よってConcordiaはローカルでそれぞれがBotではなくユーザーAPIで行われる。大きい設計変更であるので、まずは現在地点をレビューする。インプットと共有のフィールドでのDiscordにする。AIによるハーモナイザーとしてのCcはそれはそれで用意する。

> これはレビューを重点的にやる。問題ない形でかつ多用的な仕事に耐えうるAIハーモナイザーにすること。AIハーモナイザーとは人間とAIが協働的に動ける環境構築を行うもの。

- **対象**: Concordia `7ea10bc` (2026-12-03 15:50 JST)。その後 main に入ったのは依存更新 1 件だけで、結論に影響しない。兄弟リポは Lictor (`6f2ce2c`)、Revisor、Castra、Lapilli、AIFormat、Actio、Genius、Praeforma、Conflux を、Cc との接点に限って読んだ。
- **進め方**: 18 の観点ごとに調査員が読み、別の調査員が根拠行を開いて反証を試み、網羅性の批評で抜けを洗い出した。抜けのうち結論に効くもの (Lictor の起動、他者データの扱い) は直接確かめた。規約は提供元の一次情報を取得して条文を抜き出した。Anthropic の条文は抜き出し・反対読みの検証・原文との機械照合まで行い、Discord・OpenAI・Google は原文から直接引いた。
- **しなかったこと**: コード・設定の変更、テスト、ビルド、サービスの起動。稼働中の DB の設定値も見ていない。このため「既定で動く」はコードの既定値とチェックイン済みの `excubitor.catalog.yaml` から判断しており、運用ホストで実際に ON かどうかは分からない。
- **規約の読み**: 文言の読み取りであって法的助言ではない。Claude Code の法務ページ自身が、認証方法の使い方の個別の相談は Anthropic の営業窓口へ、と案内している。
- **状態**: LLM が作成した draft。人間の承認や実機での評価はまだ無い。

規約の条文の引用は末尾の「付録: 規約の条文」にまとめた。

## 基準

指示の文言から、レビューの物差しを次のように置いた。P は方向、Q は品質。

| 記号 | 基準 | 意味 |
|---|---|---|
| P1 | 本人の権限と判断 | 他者のタスクや依頼は入力であって命令ではない。AI の起動、指示の受け入れ、ツールの許可、質問への回答、マージなどの動作は、その Cc を動かしている本人の権限と判断を経る |
| P2 | 各人ローカル | 各人が自分の PC で自分の Cc と自分の AI アカウントを使う。1 人のホストとログインで他人の依頼を処理しない |
| P3 | Discord は入力と共有の場 | 自分の AI との会話を共有しつつ動かす。Discord は他者の入力を受け、自分の会話を見せる場になる |
| P4 | ハーモナイザーの分離 | AI による調整役 (ハーモナイザー) は個人の Cc とは別に用意する |
| P5 / Q1 | 問題ない形 | AI 提供元と Discord の規約、安全性、プライバシーの面で問題がない |
| Q2 | 多用途な仕事に耐える | コード以外の仕事、複数の AI 提供元、長時間の運用に耐える |
| Q3 | 環境構築である | ハーモナイザーは人間と AI が協働できる環境を作る側に立ち、他者のために AI を代行実行するサービスにならない |

### 「Bot ではなくユーザー API」の 2 つの読み

指示の「ローカルでそれぞれが Bot ではなくユーザー API で行われる」は 2 通りに読める。このレビューはどちらとも決めず、両方で評価した。

- **(a) Discord 側をユーザー単位にする**: 共有の Bot 1 つではなく、各人の単位で Discord とつながる。
- **(b) AI 側を各人のアカウントにする**: 1 人のホストの AI ログインではなく、各人が自分の AI アカウントで動かす。

規約の章で見るとおり、(a) を「各人の Discord ユーザーアカウントのトークンで本人として自動操作する」と取ると Discord の規約に反する。(a) を規約の内側で実現する形は、各人が自分の Bot アプリを作る (Anthropic 公式の Discord チャンネルプラグインと同じ形) か、ユーザーインストール型アプリ・webhook を使う形になる。(b) は Anthropic の文言とよく合う。

## 結論

1. **今の Cc は「1 人のホストと 1 つの AI ログインで、他の参加者の入力を処理する共有サービス」として作られている。** Cc を動かしている本人 (owner) という概念が、データにも権限モデルにも無い。他者の発言・フォーラム投稿・カード操作が、本人の判断を経ずに本人の AI を動かす経路が、既定の構成でも複数ある。P1 と P2 に正面から反する。
2. **規約の面では、今の形が最も危うい。** Anthropic の個人向け規約は「アカウントを他人が使える状態にしてはならない」と書き、利用ポリシーは「consumer subscription 経由でリクエストを流すサービス」を名指しで禁じている。他者の投稿が運用者のサブスクリプションで AI を起動する今の形は、この文言に最も近い。逆に「各人が自分のサブスクリプションで、改変していない Claude Code にログインして使う」ことは、Claude Code の法務ページが妨げないと明記している。今回の方向 (各人ローカル・本人の判断) は文言とよく合う。
3. **「Bot ではなくユーザー API」を Discord のユーザーアカウントの自動操作と取ると、Discord の規約に反する。** Discord はセルフボットを禁止し、アカウント停止があり得ると書いている。規約の内側で「ユーザー単位」にする方法は、各人が自分の Bot アプリを作る形 (Anthropic 公式の Discord チャンネルプラグインがこの形)、ユーザーインストール型アプリ、webhook での共有になる。AI 側を各人のアカウントにする読みは、Anthropic の文言とよく合う。
4. **ハーモナイザーの土台は厚いが、本人の線が引かれていない。** 環境構築にあたる機能 (セッション登録、競合の注意、引継ぎ、決定的なハーネスゲート、人間待ちの集約、コストの可視化) が src の約半分を占め、そのまま使える。一方、Cc 自身が AI を動かす層が約 4 分の 1 あり、環境構築と代行実行を分ける線がコードのどこにも無い。
5. **多用途と長時間運用には、まだ耐えていない。** 成熟しているのはコード変更から PR までの一本だけで、プロジェクト = git リポジトリが前提になっている。イベントループの停止が原因不明のまま残り、本体に再起動・終了の契約が無く、データは上限なく増えている。
6. **過去の明示決定の多くが、今回の方向と逆を向いている。** 2026-10-03 の起動承認の廃止、子会社への AI 予算の配分、拠点間の調査、自動継続や自動回答の既定 ON、直近 3 日のオートループ (承認待ちなしの委託、質問で止まらない、スタンピード) など。設計を変えるには、どれを取り下げるかを neco が決める必要がある。
7. **公開リポジトリに、運用者を特定できる値が入っている。** 所有者の Discord ユーザー ID、本社 guild の ID、公開ホスト名、組織名を値に持つ判定ロジックがある。今回のような「他者が AI を動かせる経路」の一覧と組み合わさると攻撃の手掛かりになるので、このレビュー自体の公開範囲も含めて扱いを決める必要がある。

## 現在の Cc の姿

### 何でできているか

- TypeScript / Node.js の 1 プロセス (Hono + better-sqlite3) が `127.0.0.1:11111` で動き、Discord Bot もこのプロセスに埋め込まれている。ワーカー (control / cost / chat / workflow) を分けて動かす構成もあるが、同じマシンで同じ DB ファイルを共有する分離で、マシンをまたぐ手段は連合 (federation) だけ。
- 規模はテスト以外の `src` が 2433 ファイル・約 24 万行。合成ルートの `startBackend` が約 3470 行あり、名簿・部署・子会社・予算などの組織機能も無条件に組み立てる。`src/discord` は 262 ファイルで、39% が他の業務機能を import し、27% が DB を直接読む。Discord のアダプタというより、Discord を画面にした組織アプリになっている。
- AI は Cc が API キーで呼ぶのではなく、ホストに入っている CLI (claude / codex / gemini / grok / agy) を子プロセスで起動して動かす。対話セッションは Lictor が端末で包み、ヘッドレスの単発呼び出しは Lapilli の one-shot が API キー類を環境から除いて `claude -p` を起動する。認証はその CLI に保存されたログイン、つまり Cc を動かしている OS ユーザーのサブスクリプションになる。

### 何をしているか

81 のドメインを機能の性格で分けると、次のようになった (手作業の分類。境界の曖昧なものを X に寄せると X 34%・E 37% で拮抗する)。

| 区分 | ドメイン数 | src のファイル比 | 例 |
|---|---|---|---|
| E: 環境構築 (人と AI が協働する場を作る) | 39 | 46.7% | セッション登録と競合の注意、ロスト検知とワーカーのリース、引継ぎ、LLM を使わない決定的なハーネスゲート、人間待ちの集約、共通ツール、コストの可視化 |
| X: Cc 自身が AI を動かす主体になる | 14 | 24.0% | 委託、依頼窓口、子会社の受付、技術相談、チーム相談の自動返信、拠点間の調査、バグ報告の仕分け |
| O: 会社運営 | 17 | 16.8% | 本社・子会社、社員名簿、部署、予算、報奨 |
| 基盤 | 11 | 12.4% | 永続化、HTTP、設定 |

E の中核は実装済みで、設計を変えてもそのまま使える。ハーモナイザーの資産は厚い。一方で、X の層と、O の層が前提にしている「1 つの Cc を複数の人が使う」形が、今回の方向と正面からぶつかる。

`spec/ux/product.md` の存在意義「全てのAIと人間が調和する空間を提供する」と呼称「ハーモナイザー」は 2026-09-07 の neco の明示定義である。ただし同じ文書の対象利用者は「仕事を配分する本社・子会社の担当者」を含み、複数人が 1 つの Cc を使う前提で書かれている。README は今も Cc を AI コーディングエージェントの協調サービスとして説明しており、位置づけが文書の間で揃っていない。

## 規約の一次情報から読めること (P5・Q1)

取得した一次情報: Anthropic の Consumer Terms (2025-10-08 発効)、Usage Policy (2026-11-12 版)、Commercial Terms (2025-06-17)、Claude Code の文書 (法務、認証、ヘッドレス、channels、Remote Control、セッション共有、Agent SDK 概要、Claude Tag)、公式 Discord チャンネルプラグインの README と ACCESS、Discord の利用規約・Developer Policy (2024-07-08 発効)・Developer Terms・セルフボットの記事・開発者文書、OpenAI の利用規約と Usage Policies、Gemini CLI の規約説明と Google の生成 AI 禁止用途ポリシー。条文の原文は末尾の付録に置いた。

### Anthropic

- **アカウントは本人のもの**: 認証情報を共有してはならず、「アカウントを他人が使える状態にしてもならない」。アカウントの下で起きた活動はすべて本人の責任になる。他者の投稿が運用者の確認なしに運用者のアカウントでセッションを起動する今の形は、この第 2 文に近い。条文に「使える状態」の定義は無く、確定はしない。
- **自動アクセス**: Bot・スクリプトなど人間以外の手段によるアクセスは、API キー経由か Anthropic が明示的に許す場合を除いて禁止。Claude Code の文書は `claude setup-token` を「CI パイプライン、スクリプト」向けに、無人で動くセッションにも触れて案内している。ただし、それが規約の「明示的に許す場合」に当たるとはどこにも書いていない。
- **他人のためにサブスクリプションを流さない**: 利用ポリシーは「consumer subscription 経由でリクエストを流すサービス」を名指しで禁じる。Claude Code の法務ページは、第三者開発者が利用者に代わって Free / Pro / Max / Ultra の認証情報でリクエストを流すこと、Claude.ai の認証情報やセッショントークンを集めて保管・仲介することを認めない。この文言は誰の認証情報かを問わないので、設計変更の後でも、Cc が各人の認証情報を預かって中継する作りにすると同じ文言に掛かり得る。
- **妨げられない形**: 同じ法務ページは「エンドユーザーが自分の Claude サブスクリプションで、改変していない Claude Code バイナリにサインインすること」を妨げないと明記している。ただしこれは開発者向けの制限からの除外で、誰の依頼で起動してよいか、自動で起動してよいかまでは述べていない。
- **個人利用の前提**: Pro / Max / Ultra の利用上限は「Claude Code と Agent SDK の通常の個人利用」を前提にしている。禁止条項ではないが、1 つのサブスクリプションで複数人の依頼を処理する形はこの前提から外れる。
- **API キーで共有サービスを動かす道**: Commercial Terms は、API キーで「自分の顧客・エンドユーザー向けの製品やサービス」を動かすことを許している。ハーモナイザーが AI を呼ぶなら、こちらの契約で呼ぶのが文言上素直になる。その場合も Claude Code を他人向けに動かすなら「各エンドユーザーが自分の資格情報で認証する」条件が掛かる。
- **その他**: 個人向けの利用者は 18 歳以上。利用者と直接やり取りする消費者向けのチャットボット・エージェントは、相手が AI と話していることを開示しなければならない。違反と判断されれば予告なく措置され得る。

### Claude Code の公式の協働機能

Anthropic は「自分のセッションに外からの入力を入れる」ための公式の形を出している。channels (研究プレビュー) と公式 Discord チャンネルプラグインで、**各人が自分の Discord Bot アプリを作り**、自分の PC の Claude Code に自分のトークンでつなぐ。他人のメッセージは、本人が許可リストに加えた相手のものだけがセッションに届く。文書は「チャンネルで返信できる人はセッションのツール使用を承認・拒否できる。その権限を任せられる送信者だけを許可リストに入れる」と警告している。今回の方向 (他者は入力、本人の権限で動く) に最も近い公式の型で、Cc の設計の参照点になる。Team / Enterprise では組織が明示的に有効にする必要がある。

ほかに、Remote Control (本人のアカウントと端末から自分のセッションを操作する)、セッションの共有リンク (読み取りのみ)、ヘッドレス実行 (`-p`) がある。

### Discord

- **セルフボットは禁止**: 「通常のユーザーアカウントを OAuth2 / bot API の外で自動化すること (セルフボット) は禁止で、見つかればアカウント停止があり得る」。読み (a) をユーザートークンで実現する道は無い。
- **API データの扱い**: Developer Policy は、表明した機能に必要な範囲を超えて API データを使うこと、利用者やその関係を profiling することを禁じ、アプリへのオプトアウト・ブロック・取り外しの判断を尊重するよう求め、メッセージ本文を AI モデルの学習に使うことも禁じる。推論の入力として LLM に渡すことは名指しされていないが、目的の限定は掛かる。アプリを 13 歳未満に向けてはならない。
- **特権 intent**: MessageContent は特権 intent で、規模が大きくなると審査が要る。

今の Cc で特に当たりやすいのは、公開コードから技術レベルを推定して依頼者メモに持つ機能 (2026-12-01、`6596230`) と、Discord で発言した人を自動で名簿に載せる動きである。profiling の禁止、目的の限定と緊張する。

### OpenAI と Google

OpenAI の利用規約にも「アカウントの認証情報を共有したり、アカウントを他人が使える状態にしたりしてはならない」とあり、Anthropic と同じ構図になる。Codex CLI を ChatGPT ログインで使う場合の個別の規律は、取得できた文書には無かった。Gemini CLI は、Google アカウントでのログイン、Gemini API キー、Vertex AI の認証ごとに適用される規約が変わると説明している。xAI (grok) の規約は取得できず、未確認。

### 構成ごとの見立て

文言からの読みで、提供元の判断ではない。

| 構成 | 見立て |
|---|---|
| 今の形: 他者の投稿が運用者のサブスクリプションで AI を起動する | 「アカウントを他人が使える状態にしない」「consumer subscription 経由でリクエストを流さない」の文言に最も近い。最も危うい |
| 各人がローカルで自分のサブスクリプションの Claude Code を使い、他者の入力は本人が採ったものだけ入る | 法務ページが妨げないと明記した形に最も近い |
| 同上で、本人が許可リストに入れた相手の入力は確認なしで入る | 公式 Discord プラグインと同じ形。許可した相手が本人の権限を代行することになり、P1 の「本人の判断」をどの粒度で求めるかの決めごとになる |
| ハーモナイザーが Console の API キーで AI を呼ぶ | Commercial Terms の許す範囲。利用は API キーの持ち主に課金され、仲介・再販にならないことが条件 |
| ハーモナイザーが運用者のサブスクリプションで AI を呼ぶ | 今の形と同じ問題が残る |
| ハーモナイザーは AI を呼ばず、決定的な処理だけをする | 規約上の論点がほぼ消える |
| Discord: 共有 Bot 1 つが全投稿を読み、保存し、LLM に渡す (今の形) | 目的の限定、profiling の禁止、特権 intent の条件に照らした点検が要る |
| Discord: 各人のユーザートークンで自動操作する | セルフボットとして禁止 |
| Discord: 各人が自分の Bot アプリを持つ / ユーザーインストール型アプリ / webhook で共有だけする | 公式の手段の範囲 |

## 他者の入力が本人の AI を動かす経路 (P1)

各観点の調査で 300 を超える経路を洗い出した (重複を含む)。重複を除いて主なものを並べる。「既定」はコードの既定値とチェックイン済みの catalog での状態。

### 既定の構成で動くもの

| 経路 | 誰が起こせるか | 何が起きるか | 本人の判断 |
|---|---|---|---|
| セッションのスレッドへの通常の発言 (Discord、Slack も同じ) | Bot 以外の全員。名簿外を含む | 「「表示名」さんからの指示: 本文」として稼働中の AI へ注入 (`src/discord/ingress.ts:418-474`) | 無い。役職の `converse` は定義だけで、どこでも判定されていない (`src/staff/roles.ts:85`) |
| Session フォーラムへの投稿、`/spawn` | 名簿外を含む全員 (`session_spawn` の最低役職は staff。2026-10-03 に承認を廃止) | ホストで AI セッションが起動し、投稿が初回指示になる。指示文は「最初に質問せず、意図を推定して実装・作業まで進めてください」(`src/discord/forum-spawn.ts:857-859`) | 無い。歯止めは月次予算と会社ごとのセッション上限 |
| AI の質問カード (AskUserQuestion) への回答 | カードが見える全員 (通常のセッション) | 回答がそのまま AI に渡る。回答者は記録されない | 無い |
| 子会社の受付・本社内の窓口 (desk) | 子会社 guild のメンバー | AI ガード (Sonnet) と決定的な判定を通れば委託が起動 | 無い |
| 依頼窓口 | 窓口に書ける人 | 受け付け後に自動でセッションを起動 | 無い |
| チーム相談の自動返信 | 対象チャンネルの全員 | ホストの `claude -p` が返信を生成 | 無い |
| 技術相談 | 相談者 | 相談専用のログイン 1 つで複数の相談者に答える | 無い |
| バグ報告 (バウンティ) | 報告者 | 仕分けから修正の委託まで自動で進む | 無い |
| Genius による質問への自動回答、Goal & Go の自動継続、停滞時の確認注入 | 人の入力なし | 人間向けの質問に Cc が答え、作業を続けさせる | 事前の判断カードに基づく (破壊的な操作と確信の低い質問は除く) |
| セッション終了時の Revisor への自動提出 | 人の入力なし | 作業ブランチが local PR として提出される | 無い |

### 有効にすると動くもの (既定 OFF)

| 経路 | 既定 | 有効時に起きること |
|---|---|---|
| ツール許可カード (Allow / Deny / Ask) の Discord 中継 | `discord.permission_requests_enabled` が OFF | 押した人を検証せずに許可が通る (`src/discord/permission.ts:185-218`) |
| リアクションワークフロー | 安全弁が OFF | 絵文字 1 つでヘッドレスの `claude` が `--dangerously-skip-permissions` で起動する (`src/platform/reaction-workflow.ts:1281`)。カスタムワークフローは役職の判定を通らない |
| 連合 (拠点ロール) | OFF | 本社の投稿・返信・ボタン、他拠点の問い合わせが、拠点側の判断なしに拠点の AI を動かす |
| 管制チャンネル | OFF (2026-11-16) | 一括配信が全セッションに届く |
| Slack | catalog で OFF | Discord と同じく発言がそのまま注入される |

### 連鎖

他者の投稿 → セッション起動 → 自動継続と自動回答 → 終了時の自動提出 → Revisor の自動マージ (条件は Revisor 側) → 本体の checkout が進んだ通知 → build と Excubitor 経由の再起動 (`src/deploy/watch.ts`)、という連鎖が、人の判断を挟まずにつながり得る。各段の条件 (Revisor の審査とリスク閾値、対象プロジェクト) があるので必ず最後まで届くわけではないが、本人がその場で判断する段は既定の構成に無い。

### 直近の変更の向き

直近 5 日 (2026-11-29〜12-03) にも、逆向きの機能が入っている。

- `0738d2e` 点検済みの対象タスクを承認待ちなしで委託する
- `651a716` 仕様確認の質問で止まらず、タスク本文だけで着手する
- `9ee4a27` スタンピードモード (5 枠・全プロジェクトを新しい順に消化)
- `2c95316` Discord から Windows PowerShell を実行する
- `6596230` 相談の技術レベルを公開コードから 3 段階で判定し、依頼者メモに持つ
- `986a6b8` 事前ヒアリングの役職を Discord ロールから決める

同じ向きのものもある (`cc3582a` 人同士の非公開相談 `/hideout`、`ab1f0b2` 配達の停止の判定と通知)。設計を変えるあいだも 1 日に十数件が着地しているので、変更の向きを先に揃える必要がある。

## 本人の不在と権限モデル (P1)

- **本人を表すものが無い**: `sessions` テーブルに持ち主の列が無い (`src/db/schema.ts:69-85`)。判定に使われるのは社員名簿の役職 (staff < manager < executive、`src/staff/roles.ts:84-103`) と、「直近の人間の指示者」(`src/control/requester.ts`) の 2 つだけで、どちらも「その Cc を動かしている人」ではない。名簿に無い人はヒラ社員 (staff) として扱われる。
- **指示者は自己申告から決まる**: 指示者は inject の `source` 文字列から導かれる。`source` は呼び出し側が自由に書ける文字列で (`src/api/sessions/shared.ts:110`)、人間の発言の `source` も作れる。本人が端末や WebUI で打った入力は指示者として数えられない。このため端末だけで進めたセッションはマージの認可者が決まらず (`merge_authorizer_unknown`、`src/api/prs.ts:319-333`)、他者が 1 回発言するとその人が「直近の指示者」になる。
- **ローカルの HTTP API に認証が無い**: inject、許可の応答、質問への回答、プランの承認、セッションの起動、confirm は、loopback に届けば誰の呼び出しでも通る。AI セッション自身もこれらを呼べる。Bearer が要るのは `/v1/spawn` や management など一部だけ。
- **権限の根を書き換えられる**: 社員名簿の追加・変更・削除 (`src/api/staff.ts`)、設定の保存 (`PUT /v1/admin/settings`、`src/api/settings.ts:41`) に行為者の確認が無い。保存できる設定には許可カードの中継、リアクションワークフローの安全弁、GitHub の信頼する実行者が含まれる。設定の更新は MCP ツールとして AI セッションにも渡っている (`src/mcp/settings-tools.ts:37-44`)。コメントは `adminAuth` middleware に触れるが、その実体は無い。例外は PowerShell の実行者 ID で、環境変数でしか変えられない。
- **本人に結び付いた確認は 1 つだけ**: 危険な push の WARNING を承認するときだけ、「直近の指示者かつ執行役員」が Discord のボタンで 10 分以内に 1 回承認する。これも結び付く先は指示者で、Cc の持ち主ではない。

## AI の実行と資格情報 (P2・P5)

- **AI はホストのログインで動く**: Cc は API キーを持たず、ホストの CLI に保存されたログイン (Cc を動かしている OS ユーザーのサブスクリプション) で動く。他者がきっかけの実行も同じログインを使い、依頼者ごとに切り替える仕組みは無い。技術相談だけは別の設定フォルダに人が 1 回ログインした専用のアカウントを使うが、1 つのログインで複数の相談者に答える形は同じ。
- **予算は 1 つの枠を配る台帳**: 月次予算、会社ごとのセッション上限、個人の AI 予算 (2026-10-02「報酬として AI 予算をあげる」) は、1 つのアカウントの利用枠を他者へ配る仕組みになっている。
- **認証情報を読む箇所がある**: `src/auth/anthropic-oauth-usage.ts:4-28` は `~/.claude/.credentials.json` のアクセストークンを読み、Anthropic の内部 API (`api/oauth/usage`) を直接呼んで使用量を取る。クラウド作業の経路 (`src/cloud-work/claude-adapter.ts:25-29`) も環境変数のトークンで Anthropic の API を呼ぶ。Claude Code を通さない呼び出しで、法務ページの「認証情報を集めない・仲介しない」との関係を確かめる必要がある。
- **AI 呼び出しを一括で止められない**: `CONCORDIA_DISABLE_CLAUDE` が止めるのは 4 経路 (日報、レポート、要約、ライブラリ) だけで、文書は「全経路」と書いている。Cc 自身の AI 呼び出しを 1 つの設定で止める手段は無い。
- **起動時の権限**: Lictor は、Cc が渡した引数をそのまま CLI に渡し、Lictor のプロセスの環境変数をほぼすべて子に受け継がせる (`lictor/src/wrap.ts:702-713`)。通常の Claude Code セッションに Cc は権限を外す引数を付けていないので、ツールの確認は Claude Code 本体と本人の設定 (Castra の `.claude/settings.json` の許可一覧など) に従う。権限を外すのはリアクションワークフローのヘッドレス実行 (既定 OFF) だけ。Codex は、catalog の設定などの条件がそろうと `--sandbox danger-full-access --ask-for-approval never` で起動する (`lictor/src/codex-launch-policy.ts:42-43`。チェックイン済みの catalog はこの設定を入れている)。Discord のコントロールパネルの起動フォームは自由記述の CLI 引数と cwd をそのまま渡すので、ここから権限を外す引数が入り得る。

## Discord 以外の入口・連合・兄弟リポ

- Slack、音声バディ、指令ブリッジ、management、GitHub webhook、GLab-UnityHub、連合が、loopback の信頼境界の上に個別の鍵や署名で足されている。外部エージェント (Muse / dots) は共有鍵 1 本で公開経路から依頼を出せる。
- 連合は本社中心のハブ & スポークで、本社が Discord の接続と役職の正本を持ち、拠点は自分の DB・セッション・AI ログインを持つ。「マシンごとの Cc + ローカルの AI ログイン」という骨格は既にあるが、拠点は本社に従う実行先で、単位は人ではなく拠点である。
- 兄弟リポでは、Actio のチームリーダー、Praeforma の編集ロール、Cloudflare Access を通った人が、持ち主の承認なしに持ち主のマシンで委託を起動できる。Cc の変更系 API は誰の判断かを受け取らず、他者の入力が持ち主の AI を動かすかは呼び出す側の認証で決まっている。Praeforma の相談は 1 つの OAuth トークンでメンバーの入力を処理している。
- AIFormat の規則 (RULE_AI_SECURITY) にある「AI は自身の主体として動き、人の資格情報を借りない」は、今回の「私の権限と判断を持って」と言い方が逆に見える。どちらの意味で揃えるかを決める必要がある。

## 他者のデータ (Q1)

- 他者の発言・名前・ID は、チーム相談の記録、会話の入力、子会社への依頼、社員名簿 (発言すると自動登録)、依頼者メモ (技術レベルの判定を含む)、相談ログ、チャンネルのアーカイブ、単発呼び出しの記録 (プロンプトを含み、約 877MB) など、8 か所以上に保存されている。保持期限が無いものが多い。
- Discord で本人が投稿を消しても追随しない (`MessageDelete` を扱うコードが無い)。人単位で消す・書き出す手段も無い。
- 名簿への自動登録と技術レベルの判定に、告知・同意・オプトアウトの記述が無い。仕様には学生の利用を想定した記述がある。Anthropic の個人向けは 18 歳以上、Discord は 13 歳以上が条件になる。
- README の「個人データ非保管」、AIFormat の個人データ規則は、この実装と合っていない。

## 公開範囲 (Q1)

LUDIARS/Concordia は public (MIT)。リポジトリには、所有者の実際の Discord ユーザー ID (テストの定数を含め 30 か所あまり)、本社 guild の ID、`excubitor.catalog.yaml` の公開ホスト名 (management の listener、指令ブリッジ、会議リンク)、組織名を値に持つ判定ロジック、弱点の一覧 (`review/FIXLIST-2026-07-12.md`、`spec/plan/problem_logs/`) が入っている。トークンの形をした文字列は見つからなかった。外出しの計画 (`spec/plan/2026-09-04-externalize-partner-identifiers.md`) はある。

## Discord 上の主体と会話の共有 (P3)

### 誰として Discord にいるか

- Cc は Bot トークンで Gateway に 1 本つながるだけで、Discord のユーザートークン、OAuth2 のユーザー向けスコープ、ユーザーインストール型アプリはどこにも使っていない。読み (a) の「Discord 側のユーザー単位」に転用できる実装は無い。
- 本社と子会社は基本的に同じ Bot アプリで接続し、違うのは guild だけ。子会社ごとのトークン列も DB に残っていて、一部の REST 経路で使われる。別プロセスの GLab-UnityHub ワーカーも同じトークンで別の Gateway 接続を張る (`src/glab-unity-hub-worker.ts:71-77`)。
- 本体の intents は Guilds / GuildMessages / **MessageContent (特権)** / GuildMessageReactions / GuildWebhooks (`src/discord/gateway-pool.ts:34-38`)。見えるチャンネルの投稿本文をすべて受け取る。
- 投稿の名義は 3 種類ある。Bot ユーザー本人、Bot が持つ webhook の「<モデル名> · <作業名>」、人間の名前とアイコンを付けた代理投稿 (`src/discord/webhook-identity.ts:31-53`)。人間の Discord アカウント本人として投稿する経路は無い。
- 1 つの Cc が本社 guild を 1 つ占有する前提で作られている。チャンネルを名前の一致で採用し、slash command は application 単位で全置換する。古いチャンネルの掃除 (既定 OFF) を有効にすると自分の DB に無いチャンネルを消す。同じ guild に複数の Cc を置くと、互いの場を共有し、フォーラム投稿で全員の Cc が起動し、コマンドを上書きし合う (コードからの推論で、実機では確かめていない)。「各人がローカルで Cc を動かし、同じ Discord に集まる」形は、今の Discord 層のままでは成り立たない。

### 何が共有されているか

「自分の AI との会話を共有しつつ動かす」形には、今はなっていない。

- **本人のプロンプトは出ない**: 本人が端末で打ったプロンプトは Discord にも Slack にも中継されない。正規化で発言元が空になり、Discord が中継するユーザー発言は WebUI 起点と Slack 起点だけ (`src/discord/egress.ts:27`、`src/discord/egress.ts:295`、`src/platform/session-message-relay.ts:31`)。記録と WebUI には残る。
- **見えるのは AI の出力と他者の入力**: AI の返答は共有 Bot か webhook の名義で出る。他者がセッションのスレッドに書いた発言は、本人の採否を経ずに「「表示名」さんからの指示: 本文」として端末へ注入される (`src/control/requester.ts:64-66`、`src/discord/ingress.ts:418-474`)。
- **出力に秘密のマスクが無い**: 中継の実経路 (`src/discord/egress.ts:269-376`) は整形だけで、秘密を伏せる `redactSecrets` を通さない。伏せるのはツール失敗の詳細だけ (`src/messages/tool-failure.ts:102`)。許可カード (既定 OFF) もコマンドや URL の先頭 200 字をそのまま出す。
- **ホストの情報が出る**: ローカルの絶対パス、ブランチ、モデルがフォーラムの最初の投稿と状態カードに出る。ホストの Claude サブスクリプションの使用率がコストチャンネルに出る。

使える部品は多い。正規化したメッセージ層、中継してよいかを決める純関数、部署ごとの出力方針、配送台帳、WebUI のチャットは名義に依存しない。本人のプロンプトを共有に含めるかどうかは、中継対象の起点一覧の 1 行で決まっている。秘密のマスク関数 (`src/shared/redact-secrets.ts:27-39`) も既にあり、中継の手前に挟めば本文に掛けられる。ただしこの関数自身が「保険であって認可ではない」と書いており、マスクだけで共有の可否を決めることはできない。

## ハーモナイザーとしての適性 (Q2・Q3)

### 環境構築か、代行実行か (Q3)

- 環境構築 (E) の資産は厚い。セッションの登録と競合の注意、ロスト検知とワーカーのリース、引継ぎ、LLM を使わない決定的なハーネスゲート、人間待ちの集約、共通ツール、スキルとメモリの衛生、コストの可視化は、個人の Cc でもハーモナイザーでも使える。
- 一方で、Cc 自身が AI を動かす層 (X) が厚くなっている。Cc の内部から `claude -p` の実行器 (`src/rules/claude-runner.ts`) を import するモジュールはテスト以外で 37、実際に呼ぶのは 15。仕様には「Cc は LLM を内包しない」という文があるが、これは planned の仕様の文で、実装の性質ではない。
- 環境構築と代行実行を分ける線は、依存ルールにもモジュール台帳 (6 項目) にもドメイン宣言にも DB にも引かれていない。コア候補のドメイン agent-delegation の中に E と X が同居している。

### 多用途な仕事 (Q2)

- **成熟しているのはコード変更だけ**: 「登録済みの git リポジトリを変更 → 作業ブランチ → Revisor の local PR」が、入口から完了判定まで一本につながっている。既定 ON の依頼窓口は、依頼をプロジェクト (= git リポジトリ) 1 つに解決できないと止まり、標準経路でコード変更テンプレートへ worktree 付きで委託する。完了報告は branch と commit が無いと failed になり、免除は parttimer と review_only の宣言だけ。
- **仕事の種類を束ねる定義が無い**: コード以外の受け皿 (部署×形式、プロジェクトなしの相談、DB で編集できる委託テンプレート、絵文字→スキル、スキル、MCP) はあるが、別々の仕組みで、形式キー・作業方式・カテゴリ・定時ジョブ 12 本はソースに固定されている。
- **AI 提供元の中立は起動まで**: 起動できる provider は 7 種あるが、セッションの復旧は claude と codex だけ、provider 名の分岐はおよそ 120 行、内部の単発呼び出しは `claude -p` 前提。
- **チャット面**: Discord と Slack の 2 実装。境界は出力側だけで、`src/bootstrap/core.ts` だけで `src/discord` から 17 の import がある。

### 長時間の運用 (Q2)

- **イベントループの停止**: 2026-11-21 の実測で、1 秒以上の停止が約 62 回/時 (計 147 秒/時、最大 175 秒) あり、24 時間に 9 回再起動していた。この数字は修正前の時間帯を含み、175 秒はスリープの可能性があると計画書自身が但し書きしている。対策は 1 段目 (索引の追加と VACUUM の撤去) だけが入った。その後の 2026-11-30 にも 16〜74 秒の停止が記録され、採取したスタックは JS の同期処理を指していない。原因は分かっていない。
- **回復の契約が無い**: 本体の backend は `restart_policy "no"` で、未捕捉の例外の後も動き続け、SIGTERM の処理が無く、`/health` は停止やワーカーの状態を映さない。停止キューを消費する control-worker には代わりが無い。Discord の配達は詰まりを検知するが、落とした配達を再送しない。
- **データが増え続ける**: 7 日・90 日で刈る表と、上限の無い表 (終了したセッション、`blackbox_decisions`、`cost_one_shot_calls`、退避 zip) が混在し、DB は 4 か月で 0.8GB から 1.97GB になった。刈り取りの保護集合は status ごとに 200 件で切れる。
- **検証が効いているかを測れていない**: テストは 1,397 ファイルあるが、CI は Linux だけで本番は Windows。契約 301 件はすべて observe (違反しても止めない) で、UX の価値 14 項目はすべて未測定。

### 他の人が自分の PC で動かせるか (P2・Q2)

loopback 限定、`.env` 任意、外向き機能の既定 OFF は資産で、チャット無効・全ワークフロー無効の構成は回帰テストで固定されている。一方で、対話セッションの起動は Windows と macOS だけ、Lictor・Excubitor・Actio が前提、LUDIARS org の submodule への依存、`CONCORDIA_*` の環境変数がおよそ 300 種 (文書化は 98)、`E:\` を既定にした seed、個人の運用ジョブが配布物の既定に入っている、と障害が多い。参加者向けの導線は「オーナーのサーバーに入って発言すると名簿に載る」だけで、自分の Cc を立てる手順は無い。

### 人間側の体験 (Q2)

人が触れる面は厚い (Discord のテキストチャンネル 22、フォーラム 7 種、WebUI のナビ 33 項目、音声バディ、Web Push)。AI の状態を人に見せる手段 (状態タグ、状態カード、作業中表示、未回答一覧) と、人の前提を AI に渡す手段 (依頼者タグ、ユースケース、訂正、依頼者メモ、部署の出力方針) もある。

ただし面は「本社 1 つ・管理者 1 人」を前提に組まれている。未回答一覧の項目に宛先が無く、判断を仰ぐ相手の決め方は面ごとにばらばら。Web Push は全購読へ本文の先頭 180 字を送る (表示中のセッションの通知は端末側で抑える)。WebUI に利用者の識別は無い (公開ホストを有効にしたときの SSO だけ)。人間向けの語彙 (本社・子会社・社員・役職) は指揮系統を表している。UX は人間による評価も実機の評価もされておらず、個人ごとの通知設定も、許容する通知頻度の目標も無い。

## 使える足場

設計を変えるときに、そのまま、または少し直して使えるもの。

- **入力の関所が 1 か所にある**: Discord の会話は `ConversationIngressPort` (`src/discord/conversation-ingress.ts`) を通り、`passthrough` / `reject` / `held` / `inject` などの判定を返せる。ここに「本人が採るまで保留する」を足せば、P1 の入口になる。
- **AI への配達点が 1 か所にある**: 稼働中のセッションへの注入は、イベントバスから Lictor への送信の直前で `canDeliverInject` を通る (`src/api/ws.ts:172`)。観測者には元のイベントが届いたまま、AI への配達だけを止められる。配達の記録 (delivery ledger) と配達停止の判定・通知 (`ab1f0b2`) もある。
- **指示者の帰属**: 「誰の指示か」を本文に付けて渡す仕組み (`src/control/requester.ts`) がある。持ち主と他者を区別する材料として使える。ただし今は自己申告の `source` から決まるので、そのままでは認可に使えない。
- **本人に結び付いた承認の型**: 危険な push の WARNING 承認 (指示者かつ執行役員、ボタン、10 分、1 回) と、PowerShell 実行の 3 条件 (実行者 ID・チャンネル・明示のコマンド) は、「本人がその場で判断する」型として広げられる。クラウド作業 (AWS / Colab) も持ち主の承認を挟む作りになっている。
- **外からの文字列をデータとして扱う**: GitHub Issue の本文はデータとして枠に入れて渡している。他者の入力全般に同じ枠を使える。
- **秘密の伏せ字**: `src/shared/redact-secrets.ts` がある。Discord への送信 (`src/discord/egress.ts`) では使われていないので、共有の出口に掛ければよい。
- **チャットを止める設定と既定 OFF の機能**: 許可カードの中継、リアクションワークフロー、連合、管制、Slack は既定で OFF。「入力と共有の場」へ寄せるときに、外すものを個別に止められる。
- **環境構築の機能群**: セッション登録、競合の注意、引継ぎ、決定的なハーネスゲート、人間待ちの集約、コストの可視化は、ハーモナイザーの土台としてそのまま使える (「ハーモナイザーとしての適性」を参照)。
- **連合の骨格**: 「マシンごとの Cc + そのマシンの AI ログイン」は既に拠点として動いている。単位を拠点から人へ移し、本社の命令を「入力」に格下げすれば、P2 の形に近づく。

## 割り引いた点

調査の途中で出た指摘のうち、確かめて弱めた・取り下げたもの。

- 許可カード、リアクションワークフロー、連合、管制、Slack の経路は深刻だが、いずれも既定 OFF なので「既定で動くもの」から外した。運用ホストで ON にしているかは確かめていない。
- 通常の Claude Code セッションに Cc が権限を外す引数を付けている、という見立ては誤りだった。外しているのはリアクションワークフローのヘッドレス実行だけで、Codex は条件付きで外す。
- `CONCORDIA_DISABLE_CLAUDE` は「全経路を止める」という文書の記述どおりではなく、4 経路だけを止める。
- README の「個人データ非保管」は README の記述で、運用マニュアルの記述ではない。
- channels を組織で使うには、組織側で明示的に有効にする必要がある (Owner に限るとは書かれていない)。
- 公開リポジトリにトークンの形をした文字列は見つからなかった。問題は識別子と公開ホスト名に限る。

## 未確認事項

- **実行時の設定**: 稼働中の DB の設定値を見ていない。既定 OFF の機能が運用ホストで ON になっているか、名簿に誰が載っているかは分からない。
- **途中で止めた作業**: 経路の一覧の統合、過去の決定の年表、権限・端から端まで・本人に結び付いた確認の各観点の反証、3 つの視点での評価は、途中で止めた (使用上限と、neco の「止まって」による)。本文の経路の表は各観点の調査と直接の確認から組んだもので、網羅は保証しない。
- **規約**: xAI の規約、Gemini API の追加規約、Codex を ChatGPT ログインで使う場合の文書は取得できていない。Anthropic の条文は機械照合したが、Discord・OpenAI・Google の条文は原文から直接引いただけで、反対読みの検証はしていない。
- **Revisor**: 自動マージの条件 (審査とリスク閾値) は Revisor 側を読んでいない。連鎖がどこで止まるかは未確認。
- **「ユーザー API」の意味**: (a) と (b) のどちらを意図したかは neco に確かめていない。
- **兄弟リポ**: Cc との接点だけを読んだ。各リポの内部の権限モデルは評価していない。

## neco に決めてもらうこと

1. **「ユーザー API」の読み**: (a) Discord 側をユーザー単位にする、(b) AI 側を各人のアカウントにする、のどちらか、または両方か。(a) を取るなら、各人の Bot アプリ・ユーザーインストール型アプリ・webhook のどれにするか (ユーザートークンの自動操作は規約上取れない)。
2. **「本人の判断」の粒度**: 他者の入力を 1 件ずつ本人が採るのか、本人が許可リストに入れた相手は確認なしで通すのか (公式 Discord プラグインはこの形)。後者なら、許可した相手はツールの承認まで代行できることになる。
3. **取り下げる過去の決定**: 2026-10-03 の起動承認の廃止、子会社・個人への AI 予算の配分、拠点間の調査、Genius の自動回答と Goal & Go の自動継続の既定 ON、直近のオートループ (`0738d2e` / `651a716` / `9ee4a27`)、Discord からの PowerShell 実行 (`2c95316`)、技術レベルの判定 (`6596230`)。どれを止め、どれを本人の判断の後ろに置くか。
4. **ハーモナイザーの AI**: ハーモナイザーが AI を呼ぶなら Console の API キーにするか、AI を呼ばず決定的な処理だけにするか。運用者のサブスクリプションで呼ぶ形は残さない前提でよいか。
5. **他者のデータ**: 名簿への自動登録、依頼者メモ、相談ログの保持期限・削除・告知をどうするか。学生など 18 歳未満・13 歳未満の利用者をどう扱うか。
6. **公開範囲**: Discord ID・guild ID・公開ホスト名をリポジトリから外すか (計画 `2026-09-04-externalize-partner-identifiers.md` を進めるか)。このレビュー自体を public リポジトリに置くか。
7. **規則の言い方**: AIFormat の「AI は自身の主体として動き、人の資格情報を借りない」と、今回の「私の権限と判断を持って」をどう揃えるか。

## 次の段階への入口

決めごとが出たら、次の順で設計に入るのがよい。

1. 変更の向きを揃える: 上の 3 に当たる機能の新規追加を止め、既定を OFF に寄せる。
2. 持ち主を表す: Cc に「このインスタンスの持ち主」を置き、セッション・承認・マージの認可を持ち主に結び付ける。ローカル HTTP API と設定・名簿の更新に行為者の確認を入れる。
3. 入口と出口を分ける: 他者の入力は `ConversationIngressPort` で保留にし、本人が採ったものだけ `canDeliverInject` を通す。共有の出口に伏せ字を掛ける。
4. ハーモナイザーを切り出す: 環境構築の機能群と、AI を代行実行する層を分け、前者だけをハーモナイザーにする。
5. データと公開範囲を整える。

各段は spec を先に書き、Revisor の local PR で入れる。

## 付録: 規約の条文

本文で使った条文の原文。取得した文書の文言をそのまま引く。Anthropic の条文は取得した原文との機械照合を済ませている。

### Anthropic

- Consumer Terms (アカウント): "You may not share your Account login information, Anthropic API key, or Account credentials with anyone else. You also may not make your Account available to anyone else."
- Consumer Terms (自動アクセスの禁止): "Except when you are accessing our Services via an Anthropic API Key or where we otherwise explicitly permit it, to access the Services through automated or non-human means, whether through a bot, script, or otherwise."
- Consumer Terms (年齢): "Minimum age. You must be at least 18 years old or the minimum age required to consent to use the Services in your location, whichever is higher."
- Usage Policy: "Resell, proxy, or otherwise provide access to Claude through unauthorized means, including services that route requests through consumer subscriptions or misrepresent the product or client being used"
- Usage Policy (AI の開示): "All consumer-facing chatbots or AI agents that communicate directly with external users must disclose to users that they are interacting with AI rather than a human."
- Claude Code 法務: "Anthropic does not permit third-party developers to offer Claude.ai login into their own applications, or to route requests through Free, Pro, Max, or Ultra plan credentials on behalf of their users."
- Claude Code 法務: "Moreover, developers may not collect, store, or intermediate Claude.ai credentials or session tokens — sign-in to a Claude account must complete through Anthropic's own flow."
- Claude Code 法務: "**Customers may not pay for, resell, or intermediate Claude usage on their end users' behalf.** Each end user must authenticate with their own Anthropic API key, Claude subscription plan credentials, or 3P inference provider credential (Amazon Bedrock, Google Cloud's Agent Platform, Microsoft Foundry)."
- Claude Code 法務: "Nor does it prevent an end user from signing in to the unmodified Claude Code binary with their own Claude subscription, including where a platform hosts Claude Code as described under *Can customers offer Claude Code in their products?* above."
- Claude Code 法務: "Advertised usage limits for Pro, Max, and Ultra plans assume ordinary, individual usage of Claude Code and the Agent SDK."
- Claude Code 法務: "Anthropic reserves the right to take measures to enforce these restrictions and may do so without prior notice."
- Claude Code 認証: "For CI pipelines, scripts, or other environments where interactive browser login isn't available, generate a one-year OAuth token with `claude setup-token`:"
- Agent SDK 概要: "Use of the Claude Agent SDK is governed by Anthropic's Commercial Terms of Service, including when you use it to power products and services that you make available to your own customers and end users"
- Commercial Terms A.1: "Subject to these Terms, Anthropic gives Customer permission to use the Services, including to power products and services Customer makes available to its own customers and end users (“Users”)." 同じ規約は "Services under these Terms are not for consumer use." とも書く。
- Claude Code channels: "anyone who can reply through your channel can approve or deny tool use in your session."

### Discord

- セルフボットの記事: "Automating normal user accounts (generally called "self-bots") outside of the OAuth2/bot API is forbidden, and can result in an account termination if found."
- Community Guidelines 14: "Do not use self-bots or user-bots. Each account must be associated with a human, not a bot."
- Developer Policy 2: "Do not initiate processes on a user or server’s behalf without first obtaining their permission."
- Developer Policy 3: "Your Application must respect user decisions to opt out of or block the Application, as applicable."
- Developer Policy 9: "Do not direct your Application to people who are under the age of 13 or the minimum age required by the laws in their applicable countries."
- Developer Policy 15: "Do not use API Data for any purpose outside of what is necessary to provide your stated functionality."
- Developer Policy 16: "Do not use API Data to: profile Discord users, their identities, or their relationships with other users; ..."
- Developer Policy 21: "Do not use message content obtained through the APIs to train machine learning or AI models (including large language models) unless express permission is granted by Discord."

### OpenAI

- Terms of Use: "You may not share your account credentials or make your account available to anyone else and are responsible for all activities that occur under your account."
