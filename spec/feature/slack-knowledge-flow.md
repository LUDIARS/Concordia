# Slack の記事レビューとローカルナレッジ

UX-CC-KNOWLEDGE-01。記事を取り込みたい人が投稿に 📚 を付けると、同じスレッドで裏付けと条件を読める。採用担当は本社PCで根拠を確認し、判断と文書を保存する。記事受付・証拠・採用履歴の状態所有者は knowledge-flow。業務タスクの状態所有者は Actio。Slack の接続・配送は chat-platforms が所有する。

- KF-1。SQLite で記事 URL・投稿・親スレッドを確定してから Socket Mode の受領応答を行う。環境設定の監視チャンネルは `CC_KNOWLEDGE_SLACK_SCOPES=T…/C…,T…/C…`。指定が空でも 📚 の受付 (KF-9) は使える。保存先は Slack サービスが開いている本社PCの Cc SQLite。以前の投稿は収集しない。
- KF-2。記事の Actio task は記事番号で決まる（Cc が記事番号から作る task は同じものを返す）。同一URLは元の記事番号へ、同文転載は本文ハッシュで元の記事へ対応させる。Cc が利用できない間は受け付けた記事を保持する。
- KF-3。記事の本文・裏付け資料の取得、裏付けの検索、評価はすべて Cc の委託が行う（KF-7・KF-8）。ワーカーはモデルの鍵・URL・取得用の実行ファイルを持たず、外部へ直接送信しない。過去の採用記事のうち比較するものはワーカーが選んで評価の入力に渡す。新しい npm 依存、インストール時スクリプト、公開待受の追加はない。
- KF-4。採用はレビュー画面の操作で確定する。照合不足は保留。手順は番号順で提示し、技術記事のスキルは個別に採用する。採用済み Markdown と通知予約を判断と同じトランザクションに記録する。
- KF-6。監視チャンネル（環境設定の scope・登録済みの Discord/Slack 監視先と、その公開スレッド）の投稿はナレッジフローが受け持ち、Cc の通常の受付（業務投稿・セッション振り分け・チャット・リアクションワークフロー）へは回さない。記事 URL の無い投稿も同じ。自動受付 (KF-10) がオフでも振り分けは変えない（監視チャンネルは記事用のままで、📚 を付けた投稿だけを取り込む）。Slack のナレッジ検索（`@Bot ナレッジ検索`）は従来どおり先に判定する。Notion の URL（notion.so・*.notion.site）の本文は Grok ではなく、Claude の claude.ai Notion コネクタで読む（KF-7 の委託。Cc が委託先を起動する PC の Claude で Notion コネクタを認証しておく）。ナレッジフローは Notion へ書き込まない。MELPOT では結果を Slack のスレッドに投稿するだけにする（2026-11-28 人間指示）。
- KF-7。記事本文の取得経路はナレッジフローが決め、起動（spawn）と実行状況は Cc の委託が受け持つ。Notion のページは `claude-notion-knowledge-article`、それ以外（X の投稿・ふつうの Web ページ）は `grok-knowledge-article`。委託先は `# 題`・`## 原文`（本文そのまま）・`## 要約` の Markdown を保存先に書く。
- KF-8。実行は Cc に任せ、ワーカーは処理の判断だけを行う（2026-11-29 人間指示。11-28 の「裏付けの検索と本社モデルの評価は委託しない」を改める）。
  - 記事 1 件は「本文の取得 → 裏付けの検索（支持） → 裏付けの検索（反例） → 評価」の順に、それぞれ Cc の委託で進める。検索は `grok-knowledge-research`（JSON `{notes, sources:[{url,title,text}]}`、資料は 8 件まで、text は資料の該当部分をそのまま写す）、評価は `claude-knowledge-evaluation`（評価基準 `skills/knowledge-article-evaluation/SKILL.md` に沿った JSON）。
  - ワーカーが判断するのは、次に進める段階、結果の受け入れ（形の検査、引用が記事の原文と資料の text にあるかの照合。足りなければ保留）、本文の重複、比較する過去の採用記事、失敗の数え方と保留。
  - 状態は二重に持たない。処理の進み具合の正本は Actio task（Cc の `/v1/knowledge-flow` で作成・照会・変更。ワーカーは運用セッションを持たない）。委託の実行状況の正本は Cc の run で、ワーカーは run id を保存せず、同一キー（`request_key`、記事・世代・段階・試行回から決まる）で Cc に問い合わせる。結果の正本は `<CC_KNOWLEDGE_ARTICLE_DIR>/<記事番号>/g<世代>/` のファイルで、形の正しいファイルがあればその段階は済んでいる。ワーカーの表は記事の判断（open / review / done）、失敗の回数、Actio へ未送信の状態変更だけを持つ。
  - 結果が保存されないまま委託が終わる、または待ち行列を出てから 15 分を超えたら失敗として数え、次の試行回は新しいキーで委託し直す。4 回で保留にし、Actio task を blocked にする。人が Actio で task を open に戻すと数え直す。レビュー画面の再分析は世代を進め、本文の取得からやり直す。
  - 委託の run は記事の Actio task に結びつけない（run の終了で記事の task が閉じないように）。
  - 委託を起動する作業ディレクトリは Cc が決め、`/v1/knowledge-flow` の task 照会が `repo_path` として返す（Cc プロジェクトの checkout）。ワーカーは設定として持たず、そのまま委託の `cwd` に渡す。

## 起動 (2026-12-01 人間指示)

- KF-9。**📚 リアクションで起動する。** 本社の Discord のどのチャンネル（公開スレッド含む）でも、記事 URL のある投稿に 📚 が付いたら、その投稿を監視チャンネルの投稿と同じ受付（SQLite 受付 → Actio → 分析 → 採用手続き）へ渡す。Slack も `reaction_added` の `books` (📚) で起動する。
  - 結果の返信先は監視チャンネルの投稿と同じ（通常投稿は元投稿のスレッド、スレッド内投稿は同じスレッド）。
  - 押せる人は社員名簿の管理職以上（`knowledge_intake`、[staff-roster.md](staff-roster.md)）。判定は付けるたびに名簿を引く。権限の無い人は名簿への記録だけで、受け付けも返信もしない。
  - 子会社の guild では反応しない。Bot と webhook の投稿は対象外。非公開スレッドは個別に監視登録したものだけが対象。
  - 同じ投稿に何人が 📚 を付けても受付は 1 件で、返信は増えない。自動受付で受け付け済みの投稿に付けた場合も同じ。別の投稿の同じ URL は既存の記事番号を重複として知らせる。同文転載は本文ハッシュで元の記事へ対応させる (KF-2)。
  - 記事 URL の無い投稿と、投稿本文を取得できなかった場合は何も受け付けない。Slack は受付を SQLite に確定できたときだけ受領応答を返し、失敗は Slack の再送に任せる (KF-1)。
  - リアクションワークフローの有効・無効や安全弁には依存しない。📚 はリアクションワークフローで予約し、他の操作へ割り当てられない（[reaction-workflow.md](reaction-workflow.md) の `SPEC-RWF-KNOWLEDGE-RESERVED`）。
  - 実装: `src/knowledge-flow/article-triggers.ts`（受付の入口）、`src/discord/knowledge-reaction.ts`（Discord の受け口）、`src/slack/knowledge-reaction.ts`（Slack の受け口）。
- KF-10。**監視チャンネルの自動受付は設定でオン・オフする。既定はオフ。** オンのときだけ、監視チャンネル（と公開スレッド）の投稿・編集の記事 URL を自動で受け付ける。本社PCの Cc WebUI の Discord 設定「ナレッジフローの監視チャンネル」で切り替え、Discord・Slack の両方に再起動なしで反映する（`PUT /v1/admin/knowledge-channels/auto-receive`、本社PCのローカル利用者だけ）。オフの間の投稿は、後でオンにしても取り込まない。実装: `src/knowledge-flow/article-triggers.ts`、`src/knowledge-flow/watched-channels.ts`、`src/api/knowledge-channels.ts`、`web/src/pages/KnowledgeChannels.tsx`。

## 本社PCへの導入

Discord の記事も同じ SQLite 受付、Actio、分析、採用手続きを使う（KF-5）。起動は 📚 (KF-9) で、監視チャンネルの投稿・編集・スレッド返信は自動受付 (KF-10) がオンのときに受け付ける。通常投稿の結果は元投稿のスレッドへ、スレッド内投稿の結果は同じスレッドへ返す。登録した親チャンネルの公開スレッドも対象。非公開スレッドには個別登録が必要。Bot と webhook の投稿は対象外。

本社PCの Cc WebUI の Discord 設定で「ナレッジフローの監視チャンネル」に Discord チャンネルリンク、または Slack のチームID/チャンネルID を入力する。Cc チャットでは `ナレッジ監視 登録 <チャンネルリンク>`、解除は `ナレッジ監視 解除 <チャンネルリンク>`。Discord からはサーバー管理権限のある人が `ナレッジ監視 登録` を対象チャンネルに投稿してもよい。登録と解除は即時に反映される。登録は「そのチャンネルを記事用にする」指定で、取り込みは 📚 を付けた投稿（自動受付をオンにした場合は投稿すべて）。監視登録していないチャンネルでも 📚 は使える。Slack の環境設定で登録したチャンネルは引き続き環境設定で管理する。Discord Bot には対象チャンネルのメッセージ内容とリアクションを受信し、公開スレッドを作成して投稿する権限が必要。Slack の 📚 には `reaction_added` の購読と `reactions:read`・対象チャンネルの履歴読み取り・投稿の権限が必要（Bot が参加しているチャンネルが対象）。

既存の Cc ビルドに Slack 受付とワーカーが含まれる。Cc 本体で実際に使う SQLite ファイルの絶対パスを `CC_KNOWLEDGE_DB` に設定する。Slack の設定は既存 Bot を使用し、対象チャンネルのメッセージイベントと投稿権限を Slack 管理側で設定する。ワーカーは別プロセスで `node dist/knowledge-flow/local-worker.js` を使う。レビューは http://127.0.0.1:8787 。後日追加するナレッジベース URL は初版の設定に不要。

| ワーカー設定 | 値 |
|---|---|
| CC_KNOWLEDGE_DB | Cc 本体の SQLite の絶対パス（catalog が `${ARS_ROOT}/Concordia/concordia.db` を渡す） |
| CC_KNOWLEDGE_ARTICLE_DIR | 委託の入出力を置く記事の保存先の絶対パス（Excubitor Vault に登録して `concordia-knowledge` に紐付ける） |

Cc のローカル API はワーカーが既存の設定（`CONCORDIA_BASE_URL`）から決める。運用セッション、取得用の実行ファイル、検索ホスト、モデルの鍵・URL はワーカーに設定しない（KF-8）。モデルは Cc のモデル役割表で決まる。

ワーカーは Excubitor の `concordia-knowledge`（`excubitor.catalog.yaml`、autostart なし）で動かす。委託テンプレートは Cc の起動時に登録されるので、テンプレートを変えたら Cc の再起動で反映する。

ワーカー停止中は受領済みの記事を保持する。結果不明の Slack 通知は自動再送しない。設定・権限を直した後の恒久配送エラーはレビュー画面から再送する。停止・切戻しはワーカー停止と対象チャンネル設定の解除で行い、SQLite は採用履歴として保持する。

実 Slack・委託先のモデルとの接続、本社PCへの配備は導入先での確認対象。

委託（`grok-knowledge-article`・`claude-notion-knowledge-article`・`grok-knowledge-research`・`claude-knowledge-evaluation`）には、依頼・入力ファイル・保存先・保存形式だけを初期指示に渡し、Cc の協調文脈は載せない。

Discord・Slack の投稿の記事 URL を 📚 または自動受付で受け付けたら、保存と同時に元スレッドへの受付返信を予約する。
記事番号と取り込み予定を伝え、分析ワーカーの起動を待たない。同じイベントの再送は返信を増やさず、
既に登録した URL を別の投稿で受け付けた場合は既存の記事番号を重複として知らせる。

本社 Discord の「ナレッジ」で受け付けた記事は、人による採用時に Memoria の「AI記事」への登録を予約する。ワーカーは本社 PC の Memoria へタイトル・採用済み本文・原記事 URL を送る。受信側は同じ登録キーへの PUT に同じ記事番号を返す。Cc はその番号を記録し、保存済み本文を保持する。対応する投稿のスレッドには MEMORY.md を添付し、AI スキルの採用時には SKILL.md も添付する。
