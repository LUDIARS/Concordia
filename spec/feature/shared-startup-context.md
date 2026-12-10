---
title: 新規セッションへの最小共通コンテキスト
service: concordia
domain:
  - session-coordination
  - delegation-provider
status: implemented
---

# 新規セッションへの最小共通コンテキスト

> 所属ドメイン: [`session-coordination`](../domains/session-coordination.domain.json) · [`delegation-provider`](../domains/delegation-provider.domain.json)

2026-09-12 追加: [作業段階](session-work-phases.md)を初期 inject と定期確認で参照する。
設計が固まったら人間に実装開始を確認し、同じ範囲の開始指示を確認済みなら作業を進める。
Cc は設計・確認・実装・調整を稼働状態とは別に保存する。新規起動は設計、既存未記録は未確認。
定期確認は記録と会話を照合して設計の状態を再評価させ、回答待ちを解除しない。
`design-assessment` / `start-confirmation` / `implementation` / `adjustment` を追加し、
既存の PR・委託の状態も維持する。外部 workflow 取得失敗でも Cc の記録から設計評価を案内できる。

2026-09-10 neco 指示。「今後の起動のみ」。UX-CC-W1/W4/W5、CC-INV-01/02/04。
プロジェクト cwd から起動した人間操作のセッションが共通手順を見失わないための入口。

- 初期Injectを主経路とし、SessionStartと入力時のフックは同じCc判定を照合する。
  同じ設定版では再注入せず、branch・project・必須設定の変更時だけ訂正する。
- session-coordination の `shared-startup-context.ts` が探索と案内を所有する。
  configured workspace roots のうち cwd を含む最長 root を選ぶ。範囲外は設定 root が1つの場合のみ選択し、
  複数候補・未設定なら不足を明示する。プロジェクト cwd、権限、session binding を変更しない。
- 共通リストは task/branch登録、session-end、ログ保存の最小手順。
  プロジェクト別のAGENTS.md（なければCLAUDE.md）、rule/README.md、メモリ索引はCc registryで確定した本体rootだけから選ぶ。
  spawn・初期案内・案内更新は workflow を照会・保存・案内せず、workflow に応じた Revisor 手順も注入しない。
  workflow の判断は push 検討時のフックで行う（後述）。起動時の cwd に対する判断を後の作業へ持ち越さない。
  Castra の `.claude/skills/<name>/SKILL.md` と旧 `<name>.md` 形式を扱い、必要なら user `.codex/skills` を参照する。
  session-end は Castra `.claude/commands/session-end.md` を優先する。
- メモリは選定プロジェクトに対応する Claude project key の MEMORY.md だけを案内する。
  live index、Castra内 memory-backup、Archived/memory の順に実在・読取可能なものを選び、いずれも履歴資料として扱う。
  メモリ本文を起動プロンプトへ展開せず、索引から現在の作業に必要な項目だけ読む。全量復元・コピー・他project検索はしない。
- Ccが確認した絶対パスはJSON文字列として案内する。AI側のsandbox読取成功までは保証しない。
  不足・拒否時は未読を明示し、必要時に場所を確認する。登録自体を失敗させない。
- 終了手順の学習は終了の実行指示ではない。shutdownはユーザ明示指示時のみ。
  古いmemoryからpush・merge・test等の権限を取得しない。作業ポリシーもRevisorのno-pushと矛盾させない。

## ルール・スキル・自動確認

### 初期ポリシーの版と照合

UX-CC-W1/W4/W5、CC-INV-01/02/04。`startup-policy.ts` が初期案内と照合の共通組立てを所有する。
登録repo/branch/provider、本体root、DDD・通常テスト・オンタイム・作業契約の設定と案内版からrevisionを作る。workflow は版の構成要素に含めない。
設定不明はfalseと区別し、必須設定は実行許可を追加しない。`startup-policy-check.ts` はSessionStart・入力境界で再照合する。
初回は全案内、変更時は変わった項目だけをInjectする。資料の選択が変わる場合は該当する資料案内も渡す。
全案内は1セッション1回。登録時の全案内は配送予約 (scheduled) とし、配送前の再照合は予約中の案内を最新版へ差し替えるだけで別に送らない。配送は遅延処理が1回だけ行い、プロジェクト規則はその後に届ける。
フックが報告したcwd/branch/providerは登録の上書きに使わず、不一致を返す。Castra起点の明示的な子repo登録も保つ。
同時照合と古い非同期応答で新しい版を上書きしない。保存する配送状態はqueuedであり、AIの読了・受領済みとは扱わない。
SessionStartで版記録が欠けていれば初期案内を補完する。配送確認がない場合はunconfirmedと表示し、盲目的に同じInjectを繰り返さない。
設定変更の通知は次の登録更新・SessionStart・入力境界で行い、常駐監視を増やさない。

初回Injectのお願いは `rule/session-work.md` と `rule/shared-context.md` に分離し、起動文は
資料パスとCcが解決したbranchを中心にする。旧版に workflow が保存されていた場合は、過去の判定・提出手順を無効化する訂正を一度だけ通知する。スキル候補の基準は `rule/skill-selection.md`。
Geniusの判断が頻回かつ安定、または頻回作業の損失が大きい手順だけをスキル化する。
`skills/session-followup/SKILL.md` は反復する確認手順を所有し、自動実行の許可は与えない。

既存10分走査はidle/cooldown/未回答/人間応答ゲートを維持し、候補のsession task、親としての委託、
workflow別PR状態からstateを判定する。PRはsessionと現在branchで絞る。
review-failed/merge-confirmation/review-wait/delegation-wait/task-active/task-blocked/reflection-needed/review-needed/unknownで
確認内容を切り替える。照会失敗はunknown。稼働中の委託を重複実行せず、レビュー中に再実装を促さない。
この状態判定はコマンド実行の権限ではない。push等の強制フックは別の実行境界で扱う。

## 新規起動セッションのGitフック

- `spawnSession` が一時領域の再利用可能なhook wrapperを準備する。repo/globalのGit configは編集しない。
  子プロセスの環境にcore.hooksPathを追加し、既存config countを保持する。準備失敗時は起動を失敗として返す。
- `pre-push` は自分のLictor sidecarからsession同一性を取得し、Ccの `POST /v1/sessions/:id/push-check`
  へ実checkout rootを渡す。Ccはworkspace内の実git状態、sessionのrepo/origin/branch、現在のworkflowを照合する。
  push を検討する照会は `push` ref 情報なしでも同じ endpoint を利用できる。毎回最新の登録一覧から判定し、初期ポリシーを参照しない。
  応答と判定イベントに workflow / allowed / reason を返す。フックは許可時も判断理由を表示する。
  登録レコードの workflow 省略は既存契約で revisor。正常取得した一覧で未登録と確認できる GitHub remote は github。
  origin 不明・重複・不正応答・照会失敗は許可しない。origin がある場合は origin、ない場合は rootPath で照合する。
  GitHub workflowだけ許可し、Rv/unknown/不一致/照会失敗/Castra rootを拒否する。
  CC-PUSH-01（Actio `actio:4e1f8e09-febd-466d-9abe-1fcfb8e9e9a1`）。workspace 外の checkout は、
  Git common dir が設定済み workspace root の `.git` で、その worktree 管理情報が実 checkout を指すときに限り
  GitHub Workflow の判定対象にできる。session の checkout・origin・branch を照合し、workspace root の
  checkout は拒否する。外部 worktree に Revisor WARNING の承認経路は適用しない。
  Rv未登録と確認済みのGitHub repoは、GitHub Appの導入やRv登録をpushの前提にしない。
  登録・workflow・refの変更やpushそのものをAPI側で実行しない。決定はsession eventへ記録する。
- Ccのアドレスは既存のcatalog由来spawn environment、LictorはLICTOR_PORTから取得し固定ポートを持たない。
  サービスの起動や再起動をhookから行わない。headless等でsidecar同一性が取れないpushは拒否する。
- 元のglobal/local hook設定を復元した子プロセスで既存hookを呼び、stdin/argv/終了コードを引き継ぐ。
  Ccの挿入スロット以後に追加されたGit設定も保持する。後続の別hooksPath、欠損・不正な設定配列は拒否し、Ccのスロットだけを除去して後続を詰め直す。
  wrapper は起動ごとに `CONCORDIA_SESSION_HOOK_DEPTH` を加算する。depth が 1 以上の再入では環境復元の不整合を失敗にせず、`git config --global core.hooksPath`（未設定時 `~/.git-hooks`）の同名実行可能 hook を stdin・argv と終了コードを保って直接実行する。候補の有無にかかわらず stderr へ `[Cc hook] reentry: <hook> → <path>` を 1 行出し、実行可能な候補がなければ成功として終了する。
  main pushやLFSなどの既存hookを削除しない。Revisor本体の公開プロセスにはこのsession環境を設定しない。
- この変更はGit hookが呼ばれる操作を対象とする。`--no-verify`、環境削除、別Gitライブラリ等の
  意図的迂回に対するOS sandboxではない。provider固有の全ツール実行を捕捉したとは主張しない。
  command routing/作業イベントの既存hookは維持し、任意shellをAIの文章判定で代替する仕組みを追加しない。

### ローカル Vitest の環境分離

Actio `actio:094fa11f-0a82-4ef4-bb24-763eb2d3280f`。UX-CC-W1 / UX-CC-S1、CC-INV-01/02。
一時 Git リポジトリを使うテストでは、Vitest の setup がテストワーカーの環境を所有する。
Cc が記録した挿入位置の `core.hooksPath` だけを除き、残る Git 設定を順番どおり詰め直す。
挿入位置があれば `CONCORDIA_SESSION_HOOK_*` も取り除く。位置の記録がなければ環境はそのまま使う。
位置や設定配列の不整合は、環境を書き換える前に setup エラーとして返す。
実セッションのフック注入とフック転送は既存の経路が所有する。

## 検証・復旧

### 承認済み委託のマージ完了（CC-DELEGATION-MERGE-01）

価値: UX-CC-PRODUCT。利用者が失うと困る状態は、委託した変更が審査通過後も追加のマージ確認待ちで未反映になること。
2026-09-26 necoの指示により、許可済みの委託は競合修正・再審査・マージ結果の確認まで継続する。
状態所有者は、審査とマージがRevisor、継続案内と完了判定がCc。自動確認は新たな権限を付与せず、既存の人間の指示を取り消さない。
不変条件: Test OKだけでは完了にしない。対応PRのmergedとマージコミットを確認する。審査中は重複提出せず通知を待つ。
通常のマージ許可を再質問しない。競合は既存変更を保って解消し、変更したheadは再審査する。明示的な人間判断要求、再審査後も100以上のリスク、未許可の範囲拡張は維持する。
マージ可のまま止まったPRは現在のhead・判定・進行中操作を照合し、対象PRの既存自動マージ判定を一度再開する。別PRの一括マージ、ゲート回避、結果不明時の再送はしない。
境界: session-followup-stateとsession-followup skill。回帰: Test OKはmerge-confirmation、mergedでも反映・残作業照合のreflection-neededとし、未回答開始確認と審査中の待機を維持する。マージ記録だけでセッション全体の完了を宣言しない。
復旧: 案内変更をrevertして再ビルドする。PR状態や権限のデータ移行はない。

### 最後に登録した作業プロジェクト

実装: `src/control/startup-policy-project.ts`、`src/control/startup-policy.ts`、`src/api/sessions/startup-policy-check.ts`、`src/api/sessions/lifecycle.ts`、`src/api/implementation-tools.ts`、`src/api/register-core.ts`。
回帰確認: `src/api/sessions/startup-policy-check.test.ts`、`src/control/startup-policy-project.test.ts`、`src/api/implementation-tools.test.ts`。

Inject の必須設定・本体資料 (projectRoot / projectCode / requirements / process) は、session の `repo_path` が登録repoの本体path またはその worktree (`<repo>/.wt-*`・`<repo>/.claude/worktrees/*`・兄弟の `<repo>.wt-*` / `<repo>-*`) と一致すればその登録から決める。
`repo_path` が登録repoに当たらない (Castra の workspace root、未登録 checkout) ときだけ、最新 `target_project` を code・本体path・project名で解決して補う。cwd を別リポへ移した後に古い `target_project` の手順が残らない (2026-10-12 #99)。workflow は Inject に含めない。
起動時の Castra repo より最新の作業登録を優先する。明示対象が未登録なら unknown とし、起動repoへ戻して推測しない。
`repo_path` の変更で projectRoot が変わったら、版の差分 (`[Cc policy update]`) に projectRoot / projectCode / process を含めて前版の対象固有案内を無効化する。
対象未指定の旧sessionだけは登録repo/originで解決する。実checkoutのrepo/branchとCastra操作ガードは維持する（UX-CC-W1、UX-CC-W4、CC-INV-01、CC-INV-02）。
実装bind成功とtarget変更で非同期に再照合し、target変更前の古い応答は破棄する。版にはproject codeを含め、配送確認済みとは扱わない（CC-INV-06）。

登録テストの一時Git fixtureはセッション対象repoではない。fixtureの準備はローカルbare repoからfetchし、セッションのpush許可やGitフックを無効化しない。develop clone検証では公開adapterだけをローカルfixture操作へ差し替え、CLIは既存のpush実装を用いる。

確認対象: 子repo/worktree・複数root・旧形式skill・欠落ファイル・共有索引のみ・既存sessionへの非再送。
ローカルでは型検査のみ。テスト・起動・再起動はユーザの明示指示なしに実行しない。
復旧はこの案内追加をrevertし再ビルド。既存資料やメモリ、稼働中セッションのデータ移行は不要。
