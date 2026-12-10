---
type: plan
title: "Concordia 親元を精査・配分のみにする修正点"
service: concordia
domain: governance
status: draft
tags:
  - design
  - federation
  - runner
  - terms
related:
  - plan/2026-12-05-distributed-execution-design.md
  - feature/federation-link.md
  - feature/separate-account-one-shot.md
updated: 2026-12-10
---

# Concordia 親元を精査・配分のみにする修正点

> **2026-12-10 の方針変更:** ランナーは Nexus に作らず、Lictor と統合する (持ち主の決定)。§8 の Nexus に関する部分 (名前、別リポジトリ・C++ での作り直し、Lapilli からの移設) はこの決定より前の案で、ランナーの置き場は Lictor と読み替える。それ以外の節 (親元から LLM を外す修正点、契約の線引き、Cernere の認証、他人のタスクの扱い) はそのまま有効。作りかけの実装 (Concordia #5・#7、LUDIARS/Nexus #1・#2) は閉じずに残してある。

調査日: 2026-12-09 (JST)。対象は LUDIARS/Concordia の main (5ffa788、12/9 08:22 のコミットまで) と、設計案 `spec/plan/2026-12-05-distributed-execution-design.md` v0.5 第 4 部。コードを読んだだけで、起動や実機での確認はしていない。

## 結論

- **個人ごとのランナーは、コード上はまだ「連合の拠点」のまま。** 設計案 v0.5 で「拠点 → ワーカー、本社 → 管制」と読み替える方針 (W1) は決まっているが、名前・既定・配分の仕組みは変わっていない。
- **親元からランナーへタスクを渡す口は無い。** 本社は今も拠点へ `spawn` と返信 (`ingress`) を送るが、拠点側で断る (T9a、F14、判断 J7)。「担当者に配る」に当たる frame は protocol に無い。
- **親元で個人契約の LLM がまだ動く。** 持ち主本人の操作 (origin=self) の起動と返信は、本社 PC の CLI ログイン (J2 で運用者の個人契約と決めたもの) でそのまま動く。今の判定は「本人なら個人契約で可」で、「親元では個人契約を使わない」という線は無い。
- **組織キーの LLM は親元に約 30 か所ある。** Cc 自身のワンショット推論 (T3) と相談 API (T9b)。うち 6 か所は精査・配分そのもの (テンプレ選択、オートループの点検、effort の判定など)。

## 1. 個人ランナーの現状

| 項目 | 今のコード | 場所 |
| --- | --- | --- |
| ランナーの実体 | 連合の拠点。同じバイナリで、`CONCORDIA_FEDERATION_LISTEN=1` が本社、`CONCORDIA_FEDERATION_HQ_URL` 等が拠点。役割を表す専用の設定は無い | `src/federation/env.ts` |
| 持ち主 | 拠点ごとに env で 1 人 (T4・T7)。両側で照合 | `src/federation/site-actor.ts`、`runtime-site-owner` |
| 本社 → 拠点 | `spawn` / `ingress` を送る。拠点は `launch_via: federation` を origin=other とみなして断り、返信も個人契約のセッションには入れない | `src/discord/commands/spawn-site.ts`、`src/discord/forum-spawn.ts`、`src/federation/remote-session-site.ts` |
| 拠点 → 本社 | hello・活動報告・ミラー (既定 OFF)。使用率の送信は撤去済み (T2) | `src/federation/protocol.ts` |
| 配分の口 | 無い。設計案 W1 の「本社の起動を持ち主への依頼の通知に変える」は未着手 | 設計案 第 4 部 §3.4 |

つまり今は「本社で拠点向けに起動を頼むと、拠点で断られて失敗する」状態で、タスクを担当者のランナーに届けて本人が手元で始める流れはまだ無い。

## 2. 親元で LLM が動く箇所

### 2.1 個人契約 (本社 PC の CLI ログイン) で動くもの

親元を「精査・配分のみ」にするなら、ここが一番の修正点。

| 箇所 | 中身 | 場所 |
| --- | --- | --- |
| 対話セッションの起動 | origin=self (持ち主の Discord/Slack の操作、管理トークン付きの WebUI) なら本社 PC で `claude` 等を起動する。`personalContractLaunchRefusal` は self を通す | `src/control/spawner.ts` 865 行付近、`src/api/spawn.ts`、`src/api/register-core.ts`、`src/api/sessions/lifecycle.ts`、`src/slack/slash.ts` |
| 走っているセッションへの返信 | 持ち主の発言・WebUI の入力は self として本社のセッションへ inject される | `src/personal-contract/inject-origin.ts` |
| 委託 (delegation) の run | 持ち主が起動したものは本社で動く | `src/delegation/launcher.ts`、`spawner.ts` 602 行付近 |
| ナレッジの「起動して試す」 | 押した人が持ち主なら self で起動 | `src/knowledge-search/trial-spawn-http.ts` |
| 残量の読み取り | 本社ホスト自身の残量 (Codex の残り枠、agy、Claude の使用量) をローカルに記録 (J2 で運用者のモデル選び用に残した) | `src/cost/codex-rate-limits.ts`、`src/cost/agy-*`、`src/cost/claude-usage.ts`、`src/model-catalog/codex-provider.ts` |

### 2.2 個人ログイン前提のまま残っているコード (今は止まっている)

| 箇所 | 今の扱い | 場所 |
| --- | --- | --- |
| 雑務の `claude -p` / `codex exec` | `--bare` 無しで親の env を引き継ぐ (個人ログインで動く形)。キューから取り出す時点で origin=other として断る | `src/chores/cli.ts`、`src/chores/service.ts` |
| 拠点間の調査 | 既定 OFF。ON にしても断る | `src/federation/inquiry-runner.ts` |
| クラウド実行 | 投入をすべて断る (T9a) | `src/cloud-work/` |
| 自動修正・経営・Conflux など | origin=self-automation / other で起動を断る | `src/control/error-fix.ts`、`src/management/runtime.ts`、`src/conflux/launch.ts`、`src/bootstrap/core.ts` 2453 行 |

断ってはいるが、判定 1 か所 (`launch-origin.ts`) に頼っている。親元では呼べないように外すほうが安全。

### 2.3 組織キー (別アカウント) で動くもの

全部 `runClaude` / `runTextCodex` (`--bare`・起動ごとの空の設定・env の許可リスト、キーが無ければ起動しない) か、相談 API の直接呼び出しを通る。個人契約には落ちない。

**精査・配分に使っているもの**

| 用途 | 場所 | LLM 無しの代わり |
| --- | --- | --- |
| Forum 投稿から起動テンプレを選ぶ | `src/discord/forum-delegation-selector.ts` | forum タグ・明示指定だけで決める |
| オートループの対象タスクの点検 | `src/bootstrap/auto-loop.ts` (judge) | 規則 (担当・ラベル・期限・ブランチの有無) で絞る |
| 委託の effort の判定 | `src/delegation/effort-blackbox.ts` | 既に `baselineEffort` の決定的な既定がある |
| 子会社の受付のガード・振り分け・名前の slug | `src/subsidiary/guard.ts`、`gate.ts`、`intent-inject.ts`、`name-slug.ts` | 要検討 (ガードは安全のための判定) |
| 依頼の意図の判定 | `src/harness/prompt-intent.ts`、`local-prompt-analyzer.ts` (ローカル LLM も使う) | 規則か、ワーカー側へ |
| 相談の情報保護の判定 | `src/consultation/safety-runtime.ts` | 相談を親元に残すなら必要 |

**作業・生成に使っているもの**

- 相談 API (Messages API / Responses API): `src/consultation/api/`
- 日報・レポート・要約フラグ: `src/daily/generator.ts`、`src/report/generator.ts`、`src/report/summary-flags.ts`
- セッション題名の要約: `src/api/sessions/prompt-title-summarizer.ts`、`register-core.ts` 888 行
- 巡回の文章生成: `src/rules/patrol-runtime.ts`、`patrol-text-runner.ts`
- ナレッジ検索・ライブラリ・ルール: `src/bootstrap/core.ts` 853〜868 行、`src/chat-worker.ts` 403 行、`src/api/library.ts`、`src/api/rules.ts`
- Notion の取り込み (コネクタ前提のため実質止まっている): `src/rules/notion-source-mcp.ts`
- 目標の抽出・進捗の判定: `src/bootstrap/daily-goal-run.ts`
- 引継ぎの要約 (compaction)、Genius の回答判定: `src/control/compaction.ts`、`src/control/goal-stop-question/judge.ts`、`bootstrap/core.ts` 3717 行
- その他: `bootstrap/core.ts` 2463・3012 行、`src/sprint-dialogues/conversation.ts`、`src/model-review/service.ts`、`src/discord/team-discussion-answer.ts`、`src/platform/reaction-workflow.ts` (headless は停止中)

組織キーなので規約上の「個人由来」ではない。ただ、親元を「精査・配分のみ」にするなら、これらを親元に残すか、組織キー専用の実行場所へ移すかを決める必要がある (§4 の論点 1・2)。

## 3. 修正点

### A. 親元で個人契約を一切動かさない (優先)

1. **役割の設定を足す。** 例: `CONCORDIA_NODE_ROLE=control` (管制) / `worker`。管制では `decidePersonalContractRoute` が origin に関係なく `personal` を返さないようにし、`spawner.ts` の入口で起動・再開・引継ぎを断る。今の `LISTEN=1` に意味を兼ねさせず、明示の設定にする。
2. **持ち主の起動を「自分のワーカーへ配る」に変える。** Discord の `/spawn`、forum 投稿、Slack の `/spawn`、WebUI の起動、委託の run、ナレッジの「起動して試す」を、管制ではセッション起動ではなくタスクの配分 (3-B) にする。
3. **inject の self の許可リストを管制では空にする。** `inject-origin.ts` の 1〜5 を、管制のセッションには適用しない (管制に個人契約のセッションが無ければ不要になるが、二重に塞ぐ)。
4. **残量の読み取りを管制で止める。** `codex-rate-limits`、`agy-*`、`claude-usage`、`model-catalog/codex-provider` の起動を管制では配線しない。J2 の「運用者のモデル選び」は、運用者のワーカー側に移す。
5. **個人ログイン前提のコードを管制から外す。** `chores/cli.ts` (雑務)、`federation/inquiry-runner.ts`、`cloud-work/` の起動部を、管制のビルド・起動では読み込まない。断る判定に頼らず、呼べない形にする。
6. **運用者自身の作業はワーカーで動かす。** 本社 PC で作業するなら、同じ PC に別プロセスのワーカーを立てて管制へ接続する (DB・作業場所・ログインを管制と分ける)。

### B. 配分の口を作る (W1 の残り)

1. **配分の frame を足す。** 例: `assignment` (管制 → ワーカー)。中身は Actio のタスク参照・題名・本文・プロジェクトコード・配った人・期限で、cwd や起動引数は含めない (T7 のとおりワーカーが自分の許可リストで決める)。
2. **ワーカー側の受け口。** 受けた配分を一覧に出し、持ち主がワーカーの端末 (WebUI・CLI) で「始める」を押したときだけ origin=self で起動する。自動では起動しない (J7。W3 の署名付き認可までこのまま)。
3. **既存の拠点向け起動を置き換える。** `spawn-site.ts`・`forum-spawn.ts` の拠点への `spawn`、拠点スレッドへの返信の転送を `assignment` と通知に置き換え、protocol の `spawn` を廃止する。
4. **結果の戻り。** ワーカーから管制へは、今の活動報告 (タスク ID・状態・時刻・結果の URL) だけ返す。セッション本文は返さない。
5. **言葉と設定の読み替え。** 拠点 → ワーカー、本社 → 管制 (env 名・DB 表名を変えるかは設計案の未決のまま)。

### C. 精査を決定的にする

1. 起動テンプレの選択を、forum タグと明示指定だけにする (`forum-delegation-selector.ts` を外す)。
2. effort は `baselineEffort` だけにする (`effort-blackbox.ts` の LLM 判定を外す)。
3. オートループの点検を規則にし、点検を通ったタスクは「起動」ではなく「担当者への配分」にする (`bootstrap/auto-loop.ts`、スタンピード)。
4. 担当者の決め方 (Actio の担当・GitHub の assignee・プロジェクトの持ち主) を決定的な表で持つ。

### D. 組織キーの処理の置き場

論点 1・2 の答え次第。親元から外すなら、組織キー専用のワーカー (設計案の「別アカウント Worker」) を作り、相談・日報・要約・巡回をそちらへ移す。親元は配るだけになる。

## 4. 決めてほしい論点

1. **精査に LLM を使ってよいか。** 組織キーなら規約上は問題ない読み (設計案 第 3 章) だが、「精査・配分のみ」を LLM 無しの意味にするなら §3-C を全部やる。推し: テンプレ選択と effort は決定的にし、子会社の受付ガードと相談の情報保護の判定だけ組織キーで残す。
2. **相談・日報・要約などの組織キーの処理を親元に残すか。** 残すなら今のまま。外すなら組織キー専用のワーカーが要る (配る相手が人ではなく組織の実行場所になる)。
3. **配分の後、誰が起動するか。** J7 を守るなら、ワーカーの持ち主が手元で押す形。管制の Discord から押して手元で動かすのは W3 (署名付き認可) と事業者への照会の後。
4. **運用者の作業を、本社 PC のワーカーとして分けるか。** 分けないと、本社 PC の個人契約が親元の処理と同じプロセスに残る。
5. **担当者が決まらないタスクの扱い。** 保留して通知だけにするか、組織キーのワーカーで動かすか。

## 5. 補足

- Lictor (セッションの PTY ラッパー、別リポジトリ) 側の LLM 利用と、Codex の信頼確認の自動承認 (F3) は今回見ていない。
- 組織キー予算 (F18、12/9 に B2・B3 まで実装) は組織キーの起動に人ごとの上限を付けるもので、個人契約とは関係しない。§3-D で組織キーの処理を移すなら、予算の判定も一緒に移す。
- 設計案の後続課題のうち、この話に効くもの: F7 (本人が管制の記録を見る手段)、F10 (`origin` / `dataClass` のワーカーでの再検証)、F11 (組織キーの対話セッションの経路)、F17 (他人が割り当てた Issue を通知だけにする配線)。

## 6. 親元の判断箇所と、抽象度の高い判断が要る所

親元の判断は約130か所あり、約110か所はID照合・表引き・数値比較・状態遷移で決まっている。LLM級の判断を使っているのは約20か所で、そのうち精査・配分そのものは5か所。配分 (誰に・どのモデルと effort で渡すか) は規則と人の選択だけで足りる。意味の判断が本当に要る精査は「依頼が安全か」「タスクが既に実装済みか」「人に確かめるべき依頼か」の3種類に絞れる。

調べ方: main (5ffa788) のコードを、入口・配分・ゲートの3領域に分けて読んだ。件数は目安で、起動しての確認はしていない。

### 6.1 決定的に決まっている判断 (LLM 不要)

| 領域 | 主な判断 | 方法 | 主な場所 |
| --- | --- | --- | --- |
| 本人確認・権限 | 持ち主か許可済みかその他か、操作の権限、Slack のボタンの操作者 | env の ID 表との照合 | `staff/owner-principal.ts`、`staff/capability-authorization.ts` |
| 起点と個人契約 | self / self-automation / other、個人契約で起動するか、inject の出所 | 認証済みの事実と許可リスト | `personal-contract/` |
| 会話の保留 | 持ち主以外の発言を保留するか、採用・破棄 | 権限区分と契約の組み合わせ、決まった語 | `conversation-hold/hold-policy.ts` |
| 振り分け先 | 拠点・部署・プロジェクト・テンプレの解決 (明示があるもの) | タグ・書式・登録表。複数なら人が選ぶ | `federation/forum-site-routing.ts`、`department-routing.ts`、`commands/spawn-site.ts`、`desk/routing-policy.ts` |
| 足りない情報 | Forum の不足の聞き返し、相談の事前ヒアリング | ルール、足りなければ質問カード | `forum-spawn-intake.ts`、`dialogue/intake.ts` |
| オートループ | 対象・並び順・同時数・停滞の打ち切り・結果の段階 | タグ・日付・件数・時刻 | `auto-loop/policy.ts`、`stampede-*.ts`、`tick.ts` |
| 委託 | テンプレの有効性、残量によるモデルの振替 (self だけ)、催促・ゾンビ検出・再投入 | 表引き・閾値・時間 | `delegation/service.ts`、`model-tier-policy.ts`、`run-watchdog.ts` |
| 予算 | 組織キー予算の起動・予約・上限、個人予算、日次ブロック、80%/100% 通知 | 数値の比較 (fail-closed) | `org-budget/`、`personal-budget/`、`cost/usage-*.ts` |
| 次のタスク | residual の割当、棚卸し (重複・古い) | Actio の順序、題名と更新日 | `taskflow/residual-blackbox.ts`、`taskflow/triage-policy.ts` |
| その他 | 保存期間、通知の時間帯、PR のマージ認可、リアクションの対応表、エラーを自動修正へ回すか | 日数・時刻・登録・対応表・正規表現 | `retention/`、`inbox/`、`pr/`、`platform/reaction-workflow.ts`、`control/error-fix.ts` |

### 6.2 LLM を使っている判断と、抽象度が本当に要るか

「要る」は自由文の意味を理解しないと決まらないもの、「一部」は規則で大半が決まり曖昧な残りがあるもの。

| 判断 | 場所 | 今の方法 | 要るか | 精査・配分か | 推し |
| --- | --- | --- | --- | --- | --- |
| 子会社の受付ガード (注入・範囲外・個人情報の検知、delegation の選択) | `subsidiary/guard.ts` ← `gate.ts` | sonnet、失敗なら拒否 | 要る | 精査 | 組織キーで残す。delegation の選択だけ表に移す |
| オートループの着手前点検 (既に実装済みか) | `auto-loop/inspection.ts`、`bootstrap/auto-loop.ts` 83 行 | sonnet。代替なし (失敗するとそのタスクを飛ばす) | 要る | 精査 | 結果は「実装済み」か「渡す」の2つだけ。ワーカーで着手時に確かめる形に移すか、組織キーで残す |
| スタンピードの事前確認 (人に確かめるか) | `auto-loop/stampede-preflight-inspection.ts` | sonnet | 一部 | 精査 | 削除・費用・公開などは語の規則で拾い、迷うものは人に確かめる側へ倒す |
| バックログ取り込みの点検 (目的・範囲の不足、重複) | `bootstrap/core.ts` 3012 行 | 既定モデル | 要る | 精査 | 組織キーで残す候補。重複は語の照合で前段を作れる |
| Forum のテンプレ自動選択 | `discord/forum-delegation-selector.ts` | sonnet。質問を出せない構成のときだけ動く | 要る | 配分 | 外す。明示 → 部署の既定 → 人への質問カードに一本化 |
| 委託の effort | `delegation/effort-blackbox.ts` | 学習ルール → haiku → キーワード表 | 一部 | 配分 | LLM を外し、学習ルールとキーワード表だけにする |
| モデル切替の提案 | `model-review/service.ts` | Genius の閾値 → haiku | 一部 | 配分の補助 | 閾値の規則だけにする |
| 子会社の intent の注入 (参考情報) | `subsidiary/intent-inject.ts` | heuristic / ローカル LLM / haiku | 一部 | 補助 | heuristic に固定する |
| 相談の安全分類 | `consultation/safety-service.ts`、`safety-runtime.ts` | 規則 → sonnet | 要る | 相談そのもの | 相談を親元に残すなら残す。外すなら相談と一緒に移す |
| 相談を閉じるときの共有判定 | `consultation/closure-service.ts` | 既定モデル + 秘密語の規則 | 要る | 作業 | 組織キーの実行場所へ移す |
| プロンプトの安全度・タスクとの関係 | `harness/local-prompt-analyzer.ts`、`api/harness-reliability.ts` | 既定はローカル LLM (Ollama の LFM2.5、127.0.0.1:11434) | 一部〜要る | セッションの補助 | ワーカーへ移す。親元の PC でローカル LLM が動いている |
| 要約の blocked / 人の判断待ちの検出 | `report/summary-flags.ts` | 一部は監査の規則、残りは sonnet | 要る | セッションの後処理 | ワーカーへ移す |
| ゴール停止の質問への自動回答 | `control/goal-stop-question/judge.ts` | 正規表現 → haiku | 要る | 作業中の回答 | ワーカーへ移す |
| 管制セッション (次の一手を決める対話の claude) と、その質問への回答 | `control-session/`、`bootstrap/core.ts` 2453・2463 行 | 対話セッション / sonnet | 要る | 配分の頭脳 | 今は起動を断っている。外して規則の配分に置き換える |
| デイリーゴールの読み取りと進捗判定 | `daily-goal-run/` | 構造化パーサ → sonnet | 一部〜要る | 評価 | ワーカーか組織キーの実行場所へ |
| チーム相談が問いかけか・答えるか | `team-discussion-conversation/answer-question.ts` | 既定モデル | 要る | 作業 | 組織キーの実行場所へ |
| ナレッジ検索の回答・タグ付け | `knowledge-search/` | sonnet / haiku | 一部〜要る | 作業 | ワーカーへ |
| 記事の評価 | `knowledge-flow/` (委託) | LLM + 照合 | 要る | 作業 | 取り込み停止中のまま |
| 題名の付け替え、ルール補完、ライブラリの退避候補 | `api/sessions/prompt-title*.ts`、`api/rules.ts`、`api/library.ts` | haiku (提案のみ) | 一部 | 補助 | 外すかワーカーへ |

判断ではなく文章を書くだけの LLM (日報、レポート、巡回の本文、引継ぎの要約、スプリント相談の回答、プロンプトの助言) は表から外した。どれも配分には関わらない。`harness/prompt-intent.ts` は本番からは呼ばれていない (テストだけ)。`chat-worker.ts` 386・432 行がリアクションの headless 実行に `runClaude` を渡している。bot 側では止めているが、どちらが効くかは確かめていない。

### 6.3 親元に残る精査

- **配分**は LLM 無しにできる。テンプレ選択と effort は規則と人への質問で足り、モデルの振替は既に閾値の規則になっている。
- **精査**で意味の判断が要るのは次の3種類。
  1. 依頼が安全か (子会社の受付ガード、相談の安全分類)
  2. タスクが既に実装済みか (オートループの着手前点検)
  3. 着手前に人に確かめるべきか、依頼として足りているか (スタンピードの事前確認、バックログ取り込みの点検)
- この3種類を組織キーで親元に残すか、規則と人への確認で置き換えるかが、§4 論点 1 の中身になる。2 は、ワーカーが着手するときに確かめれば親元に置かなくてよい。
- 残りの LLM 判断 (セッションの補助・後処理・作業中の回答) は精査・配分ではないので、ワーカーか組織キーの実行場所へ移す。

## 7. 新方針での修正点 (2026-12-09 の持ち主の決定)

持ち主の決定は次の3つ。この節は §3 と §6.3 のうち「組織キーの精査を親元に残す」案を置き換える。

- LLM の判断はすべてランナー側で行う。親元 (管制) から LLM を剥がす。
- 認証に Cr (Cernere) を加える。
- タスクランナーは複数の拠点 (管制) に接続してタスクを処理できる。

調べた版: Concordia main e72a170、Cernere main dfd6158。どちらもコードと spec を読んだだけで、起動しての確認はしていない。

### 7.1 形

- **管制 (親元)**: 受付、規則による精査、振り分け、配分の台帳、監査、組織キー予算の予約と精算、Discord / Slack の Bot。LLM も CLI も起動しない。持ち主本人のセッションも管制の PC では起動しない。
- **ランナー**: 本人の PC (または組織が置く専用の PC) で動く。自分から管制へ接続し、タスクを受け取る。LLM の判断 (§6.2 の約20か所) と作業はすべてここで動く。複数の管制に同時に接続できる。
- **Cr**: ランナーと持ち主の身元、ランナーがどの管制のタスクを受けてよいか、組織キーの受け渡しを受け持つ。今の連合の共有トークン (`hq-listener.ts` 279 行の `verifyToken`) を置き換える。

### 7.2 ランナーで動かすときの契約 (規約の線引き)

タスクワーカーの自動処理は Issue ループ (オートループ) と同じく「本人が設定した無人の処理」に当たる。オートループは今、個人契約では巡回を始めない形で止めてある (`personal-contract-auto-stop.md` 131 行)。ランナーでも同じ線を引く。

| タスクの起点 | ランナーでの契約 | 備考 |
| --- | --- | --- |
| 管制から配られたタスク (他人・組織の依頼、自動の流れ) | その管制の組織の API キー | キーが無い・上限なら止める。個人契約へ振り替えない |
| 組織外の依頼者のタスク (子会社の受付、相談) | 組織キーで Messages API を直接呼ぶ。Claude Code の CLI は使わない | 照会が済むまで CLI では受けない (設計 第 3 章の扱いのまま)。組織が置く専用のランナーだけが受ける (論点 Q1) |
| 持ち主本人の自動の処理 (定時・連鎖など) | 本人の API キーか組織キー | 個人サブスクは使わない |
| 持ち主がランナーの端末で直接操作する対話 | 個人契約 | これだけが個人サブスクで動く。管制から届いた指令では動かさない (J7 のまま、W3 まで) |

- 組織キーをランナーに置けるのは、持ち主がその組織の利用者のときだけ (設計 W2 のまま)。キー・使用量・上限は管制ごとに分け、混ぜない。
- 規約の読みは作成者の解釈で、Anthropic には確かめていない。無人の処理を個人サブスクで回すことが「明示的に許す場合」に当たるかは文言で決まらない。

### 7.3 Cr で使えるもの・足すもの

Cr には、ランナーの認証に使える仕組みが3つある。

| Cr の仕組み | 中身 | ランナーでの使い道 |
| --- | --- | --- |
| workload 認証局 (`SPEC-WORKLOAD-AUTHORITY`) | Ed25519 公開鍵の登録、宛先・action・resource の完全一致の grant、60 秒の使い捨てトークン、宛先側の introspect。登録と grant は system admin だけで、自己登録は無い | 組織が置く専用のランナー (論点 Q1) の身元。管制が introspect で確かめる |
| 端末鍵つきの OAuth (`mcp-oauth-auth.md`) | 本人の同意で、接続先 (connector) ごとに権限を選んで grant を作る。更新は端末鍵のチャレンジが要る。本人が一覧・失効できる | 個人のランナーの身元。管制ごとの connector にすれば、管制ごとの同意と失効がそのまま作れる (論点 Q2) |
| 1 回限りの委任 (`SPEC-COMPOSITE-DELEGATION`) | 本人の生きているセッションと端末に結び付いた、30 秒・1 回だけの操作の許可 | W3 (管制経由で本人の個人契約を動かす許可) を、独自の署名でなくこれで作れる候補 |

Cr 側に足すもの:

- ランナーがタスクを受ける権限の action と resource (例: `task-claim` と `control:<管制のコード>`、必要ならプロジェクト単位)。今の workload の action は固定の一覧 (operation・hq-config・vault・bundle と、Cc の `ai-spawn` / `ai-inject`) で、タスクの受け取りは無い。
- 管制を Cr の project / connector として登録する手順 (管制が複数あるので管制ごと)。
- 組織キーの受け渡し: 既存の `vault` grant (keys の完全一致) で、ランナーごとに組織キーを渡し、個別に失効できる形が使えそう。Excubitor の vault との境界は確かめていない。
- 補足: Cr には `ai-spawn` / `ai-inject` の event grant が定義されているが、Concordia のコードからは使われていない (grep で見当たらない)。

### 7.4 Concordia の修正点

**A. 管制から LLM を剥がす**

| 対象 | 修正 |
| --- | --- |
| 精査の LLM 判断 4 つ (子会社の受付ガード、オートループの着手前点検、スタンピードの事前確認、バックログ取り込みの点検) | ランナーの「着手前の精査」段に移す。管制はタスクを配る前に規則の精査だけ行い、ランナーが返す判定 (実装済み / 人に確かめる / 拒否 / 着手) を規則で処理する。受付ガードは未信頼の入力を扱うので、組織が置く専用のランナーで動かす |
| 配分の LLM 判断 4 つ (Forum のテンプレ自動選択、effort、モデル切替の提案、intent の注入) | LLM を外す。明示 → 部署の既定 → 人への質問カード、学習ルールとキーワード表、閾値の規則、heuristic 固定 |
| 相談 (`consultation/api/` の直接呼び出し、安全分類、閉じるときの共有判定) | 相談の実行をランナーへ移す。Messages API の直接呼び出しはランナー側で動かす |
| 組織キーのワンショット約30か所 (`runClaude` / `runAvailableText`。日報・レポート・巡回・要約フラグ・ゴール停止の回答・題名・ナレッジ検索など) | 判断も生成もタスクとしてランナーへ出す。要らないものは消す |
| ローカル LLM (`harness/local-prompt-analyzer.ts`、Ollama) | ランナーへ移す |
| 持ち主本人のセッション (`spawner.ts` 865 行で self を通す経路、`api/spawn.ts` ほか) | 管制モードでは起動しない。運用者は自分のランナーで動かす (J2 の見直し、論点 Q3) |
| 残量の読み取り (`cost/codex-rate-limits.ts`、`agy-*`、`claude-usage.ts`) | 管制から外す。個人契約の残量で振り分けない方針 (`personalQuotaRoutingAllowed`) と合わせ、ランナー内だけで使う |
| 個人ログイン前提のコード (`chores/cli.ts`、`inquiry-runner.ts`、`cloud-work/claude-adapter.ts`、`chat-worker.ts` の `runHeadless`) | 管制から消すか、ランナーへ移す |
| 仕上げ | 管制が LLM と CLI を起動しないことを、起動時の検査とテストで固定する (claude / codex / ollama の子プロセスを作る関数を管制のビルドで呼べなくする) |

**B. 配分の受け口 (新しいフレーム)**

- 今の連合のフレームにタスクを渡すものは無い。足すもの: タスクの提示 (offer)、受け取り (claim) と貸出期限 (lease)、生存の通知、精査の判定、進み具合、結果、組織キーの使用量 (廃止した `usage-report` とは別の名前にする)。
- ランナーが自分から取りに行く (pull)。管制は能力 (リポジトリ、事業者、その管制のキーを持つか、空き) で候補を絞り、規則で選ぶ。期限切れは再配分する。
- 組織キー予算 (F18) は管制で予約し、ランナーの使用量の報告で精算する。今の予約と精算の関数 (`org-budget/budget-settlement.ts`) をそのまま使える。

**C. Cr で認証する**

- ランナーの接続: hello の共有トークンを、Cr のトークンに置き換える。管制は Cr に照会してから受け入れる。失効は Cr で行い、管制は毎回照会する。
- 持ち主の照合: ID の対応表 (Discord / Slack / GitHub と持ち主) の正本はランナー、という設計のまま、持ち主の身元を Cr の利用者に結ぶ。
- 管制ごとの権限: どの管制のどのタスクを受けてよいかを Cr の grant で決める。

**D. 複数の管制へ接続する (設計の W2 を前倒し)**

- ランナーは接続先の管制の一覧を持ち、管制ごとに認証・送る項目・キー・予算・データ区分の上限・台帳を分ける。ある管制のタスクや結果を別の管制へ流さない。
- 決めること: 複数の管制から同時に来たときの順番とランナー全体の同時実行の上限。規則で決める (例: 管制ごとの上限と順番の回り持ち)。
- ランナーが離脱したときの各管制での削除の手順。

### 7.5 進め方の案

1. Cr: 管制の登録、タスクを受ける grant、ランナーの身元 (Q2 の決定に従う)。
2. Concordia: 配分のフレームとランナーの受け取り。まず組織キーのタスクだけを流す。
3. Concordia: 精査の LLM 判断をランナーの着手前の段へ移し、配分の LLM 判断を規則にする。
4. Concordia: 相談・ワンショット・ローカル LLM・残量の読み取りを管制から移すか消し、管制が LLM と CLI を起動しないことを固定する。
5. Concordia: 複数の管制への接続。
6. 後回し: Cr の 1 回限りの委任で W3 を作り、管制経由で本人の個人契約のセッションを動かせるようにする。

### 7.6 決めてほしいこと

- **Q1 未信頼の入力の精査をどのランナーで動かすか**: 推しは「組織が置く専用のランナーだけ」。子会社の受付や相談の本文は他人が書いた入力で、個人の PC で動かすと隔離の条件を満たしにくい。
- **Q2 個人のランナーの身元を Cr でどう持つか**: 推しは端末鍵つきの OAuth (本人が管制ごとに同意し、自分で失効できる)。workload 認証局は登録が system admin だけなので、人ごとのランナーには重い。組織の専用ランナーは workload 認証局で持つ。
- **Q3 管制の PC で持ち主本人のセッションを起動するのをやめるか (J2 の見直し)**: 推しは、やめる。管制は LLM と CLI を一切起動しない形にし、運用者も自分のランナーを使う。

## 8. 個人側を別リポジトリ・C++ で作り直す (2026-12-09 方針)

管制は Concordia (TypeScript、このリポジトリ) のまま。個人側は別リポジトリ Nexus に分け、C++ で作り直す。両者が共有するのは連合の通信の取り決め (wire protocol v1 のフレーム) だけにする。

### 8.1 個人側の役割

| 役割 | 中身 |
| --- | --- |
| MCP サーバ | 持ち主の LLM (自分の Claude Code など) と、司令塔 (Duet・dots) から呼ばれる口 |
| ワンショット | `claude -p` で 1 回の命令を実行して結果を返す |
| セッション連携 | Delegation・Lictor で子セッションを起動・注入・状態確認する |
| ランナー | 複数の管制に接続し、組織キーで動かすタスクを処理する (§7、PR1 のフレーム) |

### 8.2 MCP の口 (案)

| ツール | すること |
| --- | --- |
| `oneshot.run` | `claude -p` を 1 回動かす。入力は依頼文・プロジェクト・モデル |
| `session.start` / `session.inject` / `session.status` / `session.stop` | Delegation・Lictor 経由で子セッションを動かす |
| `runner.status` | 接続中の管制、引き受け中のタスク、組織キーの有無を返す |

どのツールも、呼び出しの起点 (持ち主がその場で操作したか、自動か) を個人側が自分で判定し、その判定で契約を選ぶ。呼び出し側の申告は使わない。

### 8.3 規約上の線引き (契約の選び方)

| 起点 | 契約 | 理由 |
| --- | --- | --- |
| 持ち主が自分の LLM セッションをその場で操作し、そのセッションが MCP を呼ぶ | 個人契約可 | 持ち主本人の対話的な利用の延長 |
| 司令塔 (Duet・dots) が持ち主のその場の依頼で呼ぶ | 既定は持ち主の API キー | エージェントが代わりに呼ぶ形は自動利用と区別しにくいため、安全側に倒す |
| 定期実行・チェックイン・Issue ループなどの自動 | 持ち主の API キー | 自己の自動化 (self-automation) は個人契約に載せない |
| 管制から配られたタスク | その管制の組織キー | §7.2 のとおり |
| 他人の依頼 | 個人側では受けない | 組織の専用ランナーだけが扱う (Q1) |

`claude -p` は環境変数 `ANTHROPIC_API_KEY` を渡すと API の課金で動く。個人側はこれで契約を切り替え、個人契約のログイン状態を自動の経路に使わない。この表は規約の読み方であって法的な判断ではない。

### 8.4 司令塔から個人の PC へ届く道 (案)

個人の PC はクラウドから直接届かないので、個人側が外向きに接続し、Duet・dots はそれを MCP コネクタとして使う。接続の認可は Cernere の MCP OAuth (端末鍵、Q2 の決定) で、コネクタごとに持ち主が同意し、一覧から取り消せる。

### 8.5 このリポジトリ (TypeScript) でやること・やらないこと

- やる: 配布のフレーム定義、管制側の選び方・貸出・結果受付の規則、仕様書。ランナーが守る規則は仕様書に書き、C++ 側が実装する。
- 後続: C++ 側へ渡すため、フレームを言語に依らない形 (JSON Schema) でも出す。
- 個人側の移行後に消す: 拠点側のコード (`site-client.ts`、`remote-session-site.ts` など) と、管制に残る起動の経路。

### 8.6 確認したいこと

- 組織の専用ランナーも、同じ C++ の実装 (起動時のモード切替) で動かすか。そうなら TypeScript 側にランナーのコードは残さない。

### 8.7 名前と役割: Nexus

名前は Nexus (2026-12-09 決定)。役割は、Concordia をはじめとする LUDIARS の各サービスと LLM をつなぐクライアントのコード。Lapilli にあるワンショット系の LLM 実装は全部 Nexus へ移す。

### 8.8 Lapilli から移すもの

| 対象 | 中身 | 扱い |
| --- | --- | --- |
| `packages/one-shot` (TypeScript、約 900 行) | `claude -p` / `codex exec` の起動の境界。役割名からモデルへの解決、空き具合でのモデル選択 (`runAvailableOneShot`)、子プロセスの環境から API キーを外す処理 | Nexus へ移す |
| `native/src/one_shot`、`native/include/lapilli/one_shot.hpp`、`native/tests/one_shot_test.cpp` (C++) | 上と同じ境界の C++ 版。CMake ターゲット `Lapilli::one_shot` | Nexus へ移す |
| `spec/feature/one-shot-availability.md`、`one-shot-compatibility.md` | 上の 2 つの仕様 | Nexus へ移す |
| `packages/llm-gateway` | 要求の整形 (キャッシュ順・要約・振り分け)。自分では LLM を呼ばない | Lapilli に残す (移すかは確認) |
| `packages/blackbox` | LLM の判断を規則へ育てる仕組み。LLM の呼び出しは利用側が注入する | Lapilli に残す |
| `native` の core / crypto / net | C++ 移植の共通基盤 | Lapilli に残し、Nexus から使う |

今の利用側: Concordia が `lib/lapilli` のサブモジュール経由で `@ludiars/one-shot` を使っている (`src/rules/claude-runner.ts`、`patrol-codex-runner.ts`、`available-text-runner.ts`、`separate-account-spawn.ts`、`separate-account-text-model.ts`、`src/federation/inquiry-runner.ts`、`src/chores/cli.ts`)。これらは管制から外す LLM 呼び出しでもあり、Nexus へ移す流れと重なる。

### 8.9 移すときに変える点: 契約の切り替え

今の one-shot は「個人契約の CLI だけで動かす」作りで、子プロセスの環境から API キーを必ず外し、API へ切り替える道を持たない。§8.3 の線引きでは自動の経路は API キーで動かすので、Nexus では起点に応じて次を切り替えられるようにする。

- 持ち主がその場で操作した呼び出しだけ: 今のとおり API キーを外し、個人契約のログインで動かす。
- それ以外 (司令塔経由・自動・管制のタスク): 持ち主または組織の API キーを子プロセスに渡す。キーは Nexus の設定から入れ、呼び出し側からは受け取らない。

### 8.10 他人のタスクの認証と API キー (2026-12-09 追加)

- **他人のタスクの疑いがあるもの:** Nexus は着手前に持ち主の認証を求める。認証は Cernere の端末鍵 (Q2 と同じ仕組み) で、持ち主がその場で承認したときだけ進める。承認が無い、期限が切れた、断られたときは動かさない。
- **疑いの判定 (案):** 依頼者が持ち主と一致しない、依頼者を確かめられない、未信頼の印 (`untrusted_input`) が付いている、本文に組織外の人の発言を含む (データ区分 `personal-data`)。どれか 1 つでも当たれば疑いありとする。判定は規則だけで行い、LLM に任せない。
- **API キー:** 各自が自分の Nexus に入れる。管制や呼び出し側からは受け取らず、フレームにも載せない。管制のタスク (`contract: org-key`) は、その管制向けに持ち主が入れたキーで動かす。キーが無ければ断る (`declined`)。
- 個人契約へは落とさない (§8.3 のまま)。
