---
id: CC-ANA-PARENT-SHEETS
title: 親の定義台帳へ型付きシートを取り込む
domain: ana-engine
status: draft
type: feature
service: concordia
---
## 設計と境界（先行記録）
UX-CC-W1/W2/W5、CC-INV-01〜04/07/08。親だけが登録・編集・版・承認・履歴を管理し、子は許可された能力で受けた工程だけを返す。#32 19f3638a の境界案。#30 afe614c6 の通信試験と非重複。#25 c3c803a6 の型付きカタログ、#26 d79d5d46 の画面、#29 c2a04317 の台帳と別の識別子を混同しない。基点 cpp/workflow-live 9ab18c61 の workflows/book、Engine、/ana/workflows と既存 operator・判断を再利用する。以前の 586c2bb3 は別候補として維持。
## 方針
- 入力するシートは group、title、definition（Book の inputs/initial/states/criteria と、任意の outputs/once/every）を持つ。頼む段には、使う部品の版 (`version`) を必ず書く。project は受信側が選択し uid と版は親が発行する。ファイルを読んでも保存・有効化・実行しない。別版への保存、読戻し、明示開始、履歴は既存の口だけ。新規に上書き可能な保存領域を作らない。
- 親に個別分岐を加えない。登録済み部品の ID、版、digest、入出力、成否と次工程はデータで結ぶ。外部の汎用ノードは独立リポジトリ。テストホストのみ固定カタログの合成提供者を注入。モデル・資格・個人情報・外部機器を呼ばない。本人判断とシステム権限は別。受付不明時には転送を繰り返さない。
- 連続開発は service-id、project-code、目標と条件を受ける上限付き周回。work-modes WM-7 は休止中。Gen5 は試遊から再試遊への専用8段であり、同等のサービス汎用シートは照合した原本に無い。既存の ANA の戻り先と maxVisits、判断を使う。旧スプリントや auto-loop の実起動はしない。
- 調整は承認済み合成参照のみ。端末では自由文を合成試験の照合参照に変換する。生文を送らない。提案・検査・確認・差分・試遊・採用または復元は版と対象を固定する。
- 巡回は設定間隔に対する模擬時計の明示起動。4 本の定義は周期 (`every`) を持たず、Book の周期での起動も設定で開くまで閉じている。個人分は人間の判断、委託は照合済み依頼だけ。失効、未知、重複、ACK 不明は自動起動しない。実行可否の最終判断は受け手にも必要。

## 確認画面と委託結果（追記）
- 親にモデル、LLM 認証、SDK、CLI、代替推論を持たせない。自由記述から端末で作るものは合成試験の参照だけ。委託結果を解釈する前に対象、版、能力、担当、受領と証跡を照合する。照合できなければ判断待ちを経て停止し、推論も起動も再代行しない。
- 判断対象にプログラムがあるときは確定した該当工程の入力を既存の判断カードで見せる。試用時は実際の合成提案の値を提示し、確認後も同じ対象と値か照合。検証時は固定 head、base、検査定義、score、証跡を表示した上で受領だけを人が判断する。重い必須検査が欠けた状態を合格にしない。

## 子の設定と実測（変更前設計）
#32 0d4b4346 に合わせ、親はモデルを持たず許可された割当を計算する。LLMが必要な登録処理だけに、割当済みの子と他の子への委託可否を定義の定数で固定する。実測は入力欄の自己申告から読まない。登録情報・設定・直近の接続と会話/照会能力・対象の認可・指定提供元を照合する。優先先が適格なら同一子のローカルNexusで完結。他の子を使えるのは開始前かつ明示的に許された設定時のみ。認可不足や提供元不一致、応答喪失では再割当しない。結果の証跡、割当先、設定と観測を後続へ渡す。親の判断カードはその値または停止理由を示す。テストは合成の登録・観測・応答だけを使用し、本社機器や実Nexusの接続確認を示さない。残る3件と数値比較は非LLM工程のみ。

子ごとに信頼するカタログの provider、model、版とその別名、許可集合、既定の別名を保持する。設定画面は合成提供者だけにあり、operator が許可済みの既定と有効状態を版付きで更新できる。観測と認可は読取専用。実行時はどの組を選んだか返し、既定の明示指定も実名に解決後固定し別のモデルへ差し替えない。未知・古い設定更新・予算外は拒否。

正本の補足。親子Ccの設定値は許可と要求だけ。観測値は登録済みNexus由来の読取専用スナップショット。実行、プロバイダー接続、会話、終了・復帰、実際に使ったモデルはNexusだけが管理し、合成試験も独立した観測応答を照合する。Ccにモデル起動口・独自セッションを実装しない。

## 管制ビュー（実装前の境界）
現行 ANA の GET services は登録宣言・許可範囲、workflows/parts はプロジェクト別の登録済み機能、runs と decisions は仕事と本人判断の台帳。ready はサービスプロセスの生存証明ではない。既存スタジオの本人確認と operator を満たす場合に、直近の仕事の進捗、判断、実行詳細への遷移を主に表示する。設定と観測は分離する。

内部 SFPC は Portus の版付き復号と権限照合後に、同じ主体で ReadChain(afterSeq) する境界を維持する。外部 WSS やブラウザから届くJSONを信頼する受信口は追加しない。以下は復号後の射影の試験契約。試験専用ホストで認証済みの合成入力だけを与え、実通信を主張しない。別環境・別ワーカー・別run・別世代・型/版違い、順序逆転と重複は不採用。欠番では差分反映を中断し同じ主体の完全スナップショットで再同期する。時刻と有効期限を示す。Actioは判断の要否、委託、停滞と実行可否。Revisorは固定head、スコア尺度と算出版、検査ごとの進捗と失敗・証跡。リスクを合格表示に変えない。サービス値のリンクを直接開かず、証跡IDで同じ画面に固定した内容を確認する。未接続時は未観測、実データで補完しない。

この Cc の側は、子から届いた写しと台帳を [管制ビュー](control-view.md) が見せる。以下の射影は隔離試験のホストの中だけで使い、本物のデータの順番や鮮度には使わない。

## 設定照合の版固定
#32 682518ab で追加された同じ子・別の子を工程IDで分離する。非推論の事前照合で provider・許可済みprofileまたは既定指定・実行条件・設定版を固定する。結果の経路は local と delegation の一方だけ。次の子の工程で同じ値に解決できない場合は開始せず、受領後の不明は照会待ちで停止。試験専用の設定値・スナップショットを本番grantの代わりには使わない。

## 正本と再現

合成定義の正本は native/tests/ana/fixtures/sheets/*.json。親の site に保存した個別の UID と版が実行時の正本となる。ファイル名から起動・認証・権限を推定しない。登録されたノード一式は独立した非公開候補の 0f5900aa7f2432a43df16af2ec7e5c12f7a1373b。manifest.json の contract.needs と outcomes[].gives が入出力、auth と classifiedEffect が承認と影響、target と capability が実行範囲。個々の工程で subject、メジャー版と pin を固定し、カタログと照合する。先頭が数字の hash も ANA の定数で検査できるよう digest-a と digest-b はそれぞれ h と固定長16進32文字の単一許可値にする。実行時にも連結前の完全な pin を照合する。

|保存名|開始入力（全件合成）|出力と停止点|
|---|---|---|
|development/continuous-development|service-id、project-code、goal は識別子。condition は cycle、goal-met、fail-test の試験条件。limit 1〜5|工程別 evidence、counter。最大5周。人の拒否で中止、試験失敗は確認後に再検査。計画生成や実開発は行わない|
|Ludellus/order-made-gaming|resource は game_id、subject は不透明な player_id、base は版。actor は guardian または self。private-ref は端末が合成文から作る参照。outcome は試遊の試験結果|照合済み提案、個別 patch、revision、採用または復元の記録。資格・観測・結果の不明は後続を止める|
|operations/actio-patrol|interval は分単位の周期、minute は模擬時刻、target は対象の合成キー|既存 session の再利用、対象外、本人確認、または委託済みの lease・ACK。対象、主体、scope、期限、承認記録、実行hashのどれかが違えば割り当てない|
|Delegation/Revisor Delegation|repo、head、base、manifest、budget と模擬結果 size、observation|score、証跡、固定版の照合済み receipt。heavy の必要証跡不足は停止。予測を正式合格にしない|
|demo/sample-count|value と threshold|比較結果。独立した再利用検査|

「この Cc」から本人確認後、ワークフロー一覧 → シートを取込 → 親で検査して編集 → 保存だけ。読戻し・編集後に「保存して動かせるようにする」を明示し、対象版の「始める」を選ぶ。例の入力は studio_sheets.py の CASES。本文の SHA-256 は秘密の保管手段ではないため合成文以外を使わない。管制ビュー → 環境 → 隔離試験で子の設定と合成進捗を表示する。この Cc の台帳からは既存の判断へ移動する。承認を代理実行しない。

既存の native ビルドに依存ライブラリがあり、独立候補のフォルダが NODES に設定された隔離環境での再現手順。B は割当済みのビルド先。最初の2行は標準ビルド手順であり、今回の部分リンク実測とは区別する。

```sh
cmake -S native -B "$B" -DCONCORDIA_NATIVE_TESTS=ON -DCONCORDIA_TEST_PROGRAMS_DIR="$NODES"
cmake --build "$B" --target concordia_ana_studio_test_host
H="$B/src/ana/concordia_ana_studio_test_host"
python3 "$NODES/verify.py" native/tests/ana/fixtures/sheets/*.json
python3 native/tests/ana/program_boundaries.py "$H"
python3 native/tests/ana/worker_boundaries.py "$H"
python3 native/tests/ana/studio_sheets.py "$H" "$B/new-shots" 1360 390
python3 native/tests/ana/control_board.py "$H" "$B/new-shots"
python3 native/tests/ana/studio_live_ui.py "$H"
g++ -std=c++23 -Inative/src native/tests/ana/progress_contract.cpp -o "$B/projection-test"
"$B/projection-test"
```

Chromium、Python Playwright、C++23、nlohmann/json が必要。手動確認は同じホストを --live で起動し、標準出力の一時ポートで http://127.0.0.1:<port>/ana/workflows を開く。隔離ホスト専用の本人確認は studio_host.cpp の試験値。標準入力で終了。再読込は同じホストの台帳内で確認する。終了後に本番へ登録・移送しない。

## 残る境界
- test-program-workers は隔離ビルドのループバックに限る。本番 API、親子間の配信、Cr の短命資格、課金、実機モデルや実際の会話、永続ACKの代用にはならない。合成の設定更新はメモリ内で同期する。Nexus のセッション状態を独自管理しない。
- progress.hpp は認証済みの割当と復号済みの型付き行を受ける投影。認証・署名・実際の ReadChain、切断復帰のネットワーク検査は別途必要。未接続のサービスに生存表示を付けない。投影の合成証跡は詳細表示まで。
- 初期状態では実行設定なし。テスト提供者を外せば同じ定義の登録済み部品が無いため実行できない。変更を戻す際は別版を選択し、合成提供者の有効なビルドを実環境へ持ち込まない。実データの移行を伴わない。
