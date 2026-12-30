---
title: Delegation でセッションを始める九つの定義
type: feature
id: CC-DELEGATION-SESSIONS
service: concordia
domain: ana-engine
status: draft
---

# セッション起動の定義と確認範囲

2026-12-30。UX-CC-W2 / W5。実装前の境界。今回は[定義](../data/delegation-sessions/)と隔離検査まで。全件で外部起動を閉じる。

- 親 Cc が定義・版、本人の権限、発火、依頼・判断・結果の台帳を持つ。能力と許可が揃う親自身も実行主体になれる。自己完結する子は同じ固定版で実行・カード生成し、親に同じ依頼番号で同期する。親での二重起動を禁止。どちらにも推論機構を足さない。
- Nexus だけが実セッション・実モデルと接続状態の正本。登録した公式 CLI/API を直接呼ぶ。Lictor の観測・判断待ち・ハーネス・履歴は任意。直接入力が非対応と確定し、別途許可と宛先の証明がある時だけ入力支援を認める。タイムアウトや拒否時の迂回、画面からの Cloud 操作は禁止。
- [画面の台帳](ana-workflow-live.md) → 判断 → [登録した仕事](session-runs.md) の session-run.start@1.0.0。item は承認した入力への不透明な参照。既存の受付形式は変えない。定義ハッシュで固定するのは方式と共通規則で、ANA の版 digest と区別する。照合器と本番プロファイルは未登録。画面で保存、起動可能表示、判断承認のいずれも実行許可を意味しない。
- 本人・Cr の期限付き委譲を要求と操作ごとに検証する。プロジェクト、リポジトリ、承認 SHA、実行先、提供元、明示モデル、費用上限・公開範囲を固定。Ex が供給する資格は参照だけ。任意の命令、URL、本文、環境変数、鍵は定義・カード・ログに持たせない。上限や持ち出しを強制できなければ停止する。
- 予約・一度だけの許可・起動受付・実行成立・各ターンの最終応答を分ける。許可か応答が消えたら同じ ID で照会のみ。台帳復元時の epoch 差異は保留。再開で別セッションを作らない。期限超過や取消受付は停止の証明にならない。
- 検収は九つの定義の厳密検査、合成イベントの正常・拒否・再送、隔離した実 ANA への登録と重複防止・登録外拒否、画面確認。実サービスは呼ばない。既存の担当枝・配備・CI を変更しない。

## 能力の照合表

調査時点 2026-12-30。表の方式名が patterns と sheets に共通のファイル名（拡張子 .json）。英字は呼び出し構文の説明に限る。実行データにコマンドは入れない。CLI の提供と Nexus による直接利用を分け、公式仕様があっても導入版の対応が分からなければ止める。

|方式|公式経路と環境|同じ会話への入力・応答の判定|この組合せの実装と証拠|
|---|---|---|---|
|codex-local|本社の [Codex app-server](https://developers.openai.com/codex/app-server/) を標準入出力で使用。thread/start でモデルを指定|thread/resume と turn/start。進行中の補足は当該 turn の turn/steer のみ。turn/completed の成功と同じ turn の最終 agentMessage が必要。中断は turn/interrupt 後に確認|Lictor に app-server の部品あり。Nexus 直接の一貫動作は未確認|
|codex-cloud|認可した [Codex Cloud](https://help.openai.com/en/articles/20001545-using-codex-cloud) 環境。本社等の認可 Nexus から公式 CLI の exec と --cloud、保存した --env を指定|Cloud の同じ thread を resume。再開時の環境・モデルはサーバー管理。元の指定との一致が読めなければ停止。最終出力と稼働状態の照会は未確認|[公式実装](https://github.com/openai/codex/blob/cfbdbdcc4a6308425c91e70d30fca332f1bdd530/codex-rs/utils/cli/src/cloud_options.rs) と [コマンド分岐](https://github.com/openai/codex/blob/cfbdbdcc4a6308425c91e70d30fca332f1bdd530/codex-rs/cli/src/main.rs) で確認。導入済み CLI の対応は未確認|
|claude-local|本社 [Claude Code](https://code.claude.com/docs/en/cli-reference) の -p、--model、JSON 出力|--resume に session_id を明示。stream-json の途中経過とエラーのない result を区別。アカウント変更や fork を許可しない|補助経路のみ。直接接続は未確認|
|claude-duet|[Claude Code on the web](https://code.claude.com/docs/en/claude-code-on-the-web) の --cloud。Duet はこの定義での呼び名。認可済みの環境とブランチだけ。別ブランチ開始の可能性があれば停止|-p と --cloud に既存 session ID を指定すると入力待ち行列に入る。応答取得は別途必要|Nexus 候補は claude-cli の起動部のみ。2.1.358 の window は窓が開いても unknown。json で ok と ID が揃えば受付。実受理・最終応答は未取得。疑似端末、ブラウザー操作を禁止|
|antigravity-local|本社の [agy headless](https://antigravity.google/docs/cli/headless/) で -p、--model、JSON|[--conversation](https://antigravity.google/docs/cli/conversations/) に完全な conversation_id を指定。同一 ID の終端 status と response を確認。終了値だけでは不可|本社の Remote の実績を流用しない。Nexus 直接は未確認|
|agent-remote|[Remote Agents](https://antigravity.google/docs/remote-agents/?tab=cli) は本社 CLI から Google 管理の認可済みプロジェクトを --remote-agent と --project で明示。初回の既定作成は禁止|--remote-agent と --conversation に同じ ID。agentview は観測用。最終応答の機械判定、停止確認は未検証|同一会話で本社 CLI の二往復が既報。今回の再試験なし。Nexus 接続は未確認。Remote Control と区別|
|muse|Muse 専用の登録先のみ。汎用の提供元や外部 API に割り振らない|専用の会話 ID、追加・照会・停止・終端契約の原本待ち。依頼受付番号では代用しない|依頼窓口と隔離試験まで。実稼働は未確認|
|grok-local|本社の [Grok Build](https://docs.grok.com/build/cli/reference) で --model、-p、--session-id を指定|[--resume と JSON](https://docs.grok.com/build/cli/headless-scripting) を使用。ACP の session/prompt と session/update は別方式。CLI の最終結果形式と対応が未検証なので混ぜない|Lictor に記録の読取部品。Nexus 直接は未確認|
|grok-cloud|[grok cloud send](https://docs.grok.com/build/features/cloud-send) と --model。既に origin にある承認済みの非公開ブランチだけ。--push、未送信差分、作業ツリー転送、TUI への切替は禁止|cloud list / get の agent ID と状況を照合。--session は既存会話のコピーを送るため追加入力に使えない。同一先への再開と最終応答は未確認|公式送信経路あり。Nexus からの一貫動作は未確認|

## 登録・状態・権限

1. [schema.json](../data/delegation-sessions/schema.json) は draft 2020-12。pattern は方式、request は承認対象、access は検証済みの権限と能力の投影、event は正規化した証跡。いずれも外部からそのまま実行できる電文ではない。未知キー、重複キー、版・型違いを拒否。方式間の値の混在は [pins.json](../data/delegation-sessions/pins.json) も合わせて拒否する。信頼する版の配布元を固定し、依頼側の pins や自己申告の権限は使わない。
2. 方式・[規則](../data/delegation-sessions/policy.json)・スキーマの順の配列を UTF-8 JSON にする。キー順は文字列の昇順、ASCII への変換と余白はなし。SHA-256 を definitionHash とする。シート単体と request 単体にも同じ手順を用い、前者を sheet、後者を bindingHash とする。入力変更は新しい承認、定義変更は新しい版を必要とする。ハッシュだけに権限はない。
3. 認可済み Nexus の機器と実行先を分ける。hq は本社、cloud は provider ごとの個別環境、dedicated は専用。実行主体の workerId は親自身にも必要。本人許可、Cr の主体・対象・scope・失効、登録した能力・観測鮮度、資格参照、固定モデル参照、プロジェクト、承認 SHA を再確認する。モデル既定値を使う時も本人が明示選択した版を事前解決して固定する。ローカル CLI も推論先へデータを送る可能性がある。非公開・最小文脈のみ。追加費用は既定 0。費用枠は USD の百万分の一単位。上限が正なら別許可が必要。Cloud では持ち出し許可も必要。明示拒否は unsupported、観測不足は not_verified。どちらも起動しない。
4. ANA の startKey と固定版から runId と段・試行番号を記録。既存の JobRuns が execution を冪等キーにして台帳へ 1 回提出する。台帳から得た requestId、attemptId、ledgerEpoch（投影の epoch）と workerId を結び、受付 ID、Nexus の会話・turn の不透明な参照を順次追記する。ID 間の同一視や名前・時刻での推定は禁止。入力時も会話と直前の turn、未使用の inputRef を照合し、追加入力の受理後は新しい turn に確定するまで待つ。提供元の ID をログに出さない。
5. 既存台帳は reserved → launching → claimed → running と終端を持つ。確認用の states は台帳を置き換えない。/v1/nexus/session-runs の予約に対し /launch の granted が permit、/receipt の accepted が受付証拠。実際の claim と開始証拠が揃って初めて started。終了には同じ提供元・モデル、会話・turn の終端成功、結果と証跡参照を要する。回答の有無と仕事の成否を区別し、失敗・取消・未実行を成功にしない。
6. 判断カードにはセッション・理由・操作・復帰先・期限を表示。依頼の本人にだけ回答権を与え、子のカードも親の一つの判断記録に戻す。許可後は元の待機に対応する turn へ戻す。判断は最長 600 秒、依頼は最長 3600 秒（時刻は Unix 秒）。拒否・失効後は実行せず、実行中の停止は停止証拠まで保留。停止口が未確認なら人に確認を求める。
7. 同じ epoch と依頼で同一イベントは無作用、同一 seq の変更や古い世代は拒否。欠番は最後の連続 seq の次から同期。lost は unknown へ移し、query で照会、found は同じ宛先での観測に限り直前状態へ戻す。許可直後の消失では受付照合まで。再起動時は保存した証跡を順に復元し、許可を再発行しない。許可が一度も出なかった場合も自動再試行しない。SFPC の照会と、会話表示の再購読や外側の WebSocket を混同しない。

## 固定した原本と未接続の箇所

- Cc f58eaf5a18eb63c34fd4129fc1d1a2fb7c202f70 の native/src/ana/connect/job_runs.cpp と native/src/session_runs/catalog.cpp を使用。既存 provider は worker と claude-cloud。九種類を台帳の新しい provider に増やさない。worker と Nexus の間で必要な直接接続アダプター、署名済み申請の解決・権限照会、実行単位の相関と最終応答の正規化は別途必要。既存登録の target 名 unbound は本番で割り当てない。
- Cc の責務案 82e4c3db8ba6c633eceff5cb1dce704d5ec206af と依頼窓口 8930ddba023894582a7179a1e6b4241a15cea934 を参照。窓口の受付を Muse の起動証拠にしない。既存の子への振り分けに加え、権限と能力が揃う親も対象にするのがこの案。
- Nexus main ee61ca594fdf44497930c71fc814820491994cd2 と候補 d5dcff43f1fc30c3d77993b6a3c631df0e779803 の spec/feature/session-run-launch.md、spec/interface/session-chat.md、native/src/launch/launch.cpp を区別。候補には予約・起動許可・受付、許した管制への会話口がある。chat-ack は最終応答ではない。Lictor を起動する経路から直接接続の成立を推定しない。
- Lictor main 44ac611b0ad906ab32bcc080a9791d6d28a68415 の spec/feature/delegation-inject.md と cpp の Codex / Grok 部品を参照。任意の入力支援には、その会話への直接入力が非対応との確定証拠、個別の lictor.input、固定宛先がすべて必要。Cloud と専用先は無効。権限の失効や接続断を非対応と見なさない。

## 隔離検収

Python 3.12、jsonschema 4、画面確認時のみ Python Playwright と Chromium が必要。C++23 と依存は native の通常手順を使う。

```sh
cmake -S native -B out -DCONCORDIA_NATIVE_TESTS=ON
cmake --build out --target concordia_ana_studio_test_host concordia_test_ana_connect_job_runs
ctest --test-dir out -R 'ana.connect_job_runs' --output-on-failure
python3 native/tests/ana/delegation_patterns.py
python3 native/tests/ana/delegation_book.py out/src/ana/concordia_ana_studio_test_host shots
```

- 最初の Python 検査はネットワークを持たない。本人の承認と提供元を模した入力で、親・子の正常な二往復と異常系列を再生する。未対応の機能にも仮の結果を与え、受取規則だけを調べる。実際の能力を追加しない。
- 次の検査は試験ホストの --live（ループバックの隔離台帳）だけに接続する。通常の Cc や実プロバイダーを指定しない。shots を省くとブラウザーだけ省略する。画面は /ana/workflows → 本人の確認 → 定義一覧 → シートを取込。sheets 配下の一件を選択して「親で検査して編集」。pattern 自体は読み込まない。保存・有効化・実行はそれぞれ別の操作。
- 九件とも実送信の登録は存在しない。承認後も台帳が拒否することを検収する。製品に配備するには本人許可と実測済みの新しい版が必要。実プロバイダーの試験、費用発生、公開、既存 PR の更新は含まない。
